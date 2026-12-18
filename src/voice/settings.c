// The models Wye downloads for whisper-server, and the "voice" settings.
#include "voice/voice.h"

#include "net/http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HF                                                                                         \
    "https://huggingface.co/ggerganov/whisper.cpp/resolve/"                                        \
    "5359861c739e955e79d9a303bcbc70fb988958b1/"

static const VoiceModel k_models[] = {
    {"tiny", "ggml-tiny.bin", HF "ggml-tiny.bin",
     "be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21", 77691713ull, "78 MB",
     "the fastest; makes mistakes"},
    {"base", "ggml-base.bin", HF "ggml-base.bin",
     "60ed5bc3dd14eea856493d334349b405782ddcaf0028d4b5df4088345fba2efe", 147951465ull, "148 MB",
     "quick, good enough for short commands"},
    {"base.en", "ggml-base.en.bin", HF "ggml-base.en.bin",
     "a03779c86df3323075f5e796cb2ce5029f00ec8869eee3fdfb897afe36c6d002", 147964211ull, "148 MB",
     "English only, better at it than base"},
    {"small", "ggml-small.bin", HF "ggml-small.bin",
     "1be3a9b2063867b937e64e2ec7483364a79917e157fa98c5d94b5c1fffea987b", 487601967ull, "488 MB",
     "good dictation in most languages"},
    {"small.en", "ggml-small.en.bin", HF "ggml-small.en.bin",
     "c6138d6d58ecc8322097e0f987c32f1be8bb0a18532a3f88f734d1bbf9c41e5d", 487614201ull, "488 MB",
     "English only"},
    {"large-v3-turbo-q5_0", "ggml-large-v3-turbo-q5_0.bin", HF "ggml-large-v3-turbo-q5_0.bin",
     "394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2", 574041195ull, "574 MB",
     "the most accurate; wants a GPU or Apple silicon"},
};

#define GH "https://github.com/ggml-org/whisper.cpp/"

static const VoiceServerBuild k_builds[] = {
    {"Linux", "x86_64", "whisper-bin-ubuntu-x64.tar.gz",
     GH "releases/download/" VOICE_SERVER_VERSION "/whisper-bin-ubuntu-x64.tar.gz",
     "a6199027fe5b4239c84171d2bca4c0ff44ec86a515494d5a39b237b212d429bd", 10413708ull,
     "whisper-bin-ubuntu-x64"},
    {"Linux", "aarch64", "whisper-bin-ubuntu-arm64.tar.gz",
     GH "releases/download/" VOICE_SERVER_VERSION "/whisper-bin-ubuntu-arm64.tar.gz",
     "da2e86ac058e1db0281167355428665b82c0d92e4506d186a3894bec55ceefef", 4623550ull,
     "whisper-bin-ubuntu-arm64"},
};

// GitHub's archive of the tag. Its bytes are not promised to stay the same: when they change,
// the sum no longer matches and nothing is built from it.
static const VoiceServerBuild k_source = {
    NULL,
    NULL,
    "whisper.cpp-" VOICE_SERVER_VERSION ".tar.gz",
    GH "archive/refs/tags/" VOICE_SERVER_VERSION ".tar.gz",
    "6896da37782405144d9c26160d51bac9eca265dfe6b15c744b25342aa46fd56b",
    10065406ull,
    "whisper.cpp-" VOICE_SERVER_VERSION};

const VoiceServerBuild *voice_server_build(const char *system, const char *machine) {
    for (usize i = 0; i < ARRAY_LEN(k_builds); i++)
        if (!strcmp(system, k_builds[i].system) && !strcmp(machine, k_builds[i].machine))
            return &k_builds[i];
    return NULL;
}

const VoiceServerBuild *voice_server_source(void) {
    return &k_source;
}

u32 voice_model_count(void) {
    return ARRAY_LEN(k_models);
}

const VoiceModel *voice_model_at(u32 index) {
    return index < ARRAY_LEN(k_models) ? &k_models[index] : NULL;
}

const VoiceModel *voice_model_find(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_models); i++)
        if (str_eq(name, str_from_cstr(k_models[i].name))) return &k_models[i];
    return NULL;
}

static void copy_str(char *out, usize cap, Str s) {
    snprintf(out, cap, "%.*s", (int)MIN(s.len, cap - 1), s.ptr ? s.ptr : "");
}

// Whether a URL may receive audio: https anywhere, http only on this machine.
static bool url_allowed(Str url) {
    HttpUrl u;
    if (!http_parse_url(url, &u)) return false;
    if (u.https) return true;
    if (!strcmp(u.host, "localhost") || !strcmp(u.host, "::1") || !strcmp(u.host, "[::1]"))
        return true;
    unsigned a, b, c, d;
    char tail;
    return sscanf(u.host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 && a == 127 && b < 256 &&
           c < 256 && d < 256;
}

static bool language_ok(Str s) {
    if (str_eq(s, S("auto"))) return true;
    if (s.len < 2 || s.len > 3) return false;
    for (usize i = 0; i < s.len; i++)
        if (s.ptr[i] < 'a' || s.ptr[i] > 'z') return false;
    return true;
}

static bool env_name_ok(Str s) {
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
                  (i > 0 && c >= '0' && c <= '9');
        if (!ok) return false;
    }
    return true;
}

static void parse_phrases(const JsonValue *o, VoiceSettings *out) {
    if (!o || o->type != JSON_OBJECT || !o->member_count) return;
    u32 n = MIN(o->member_count, 256);
    out->phrases = calloc(n, sizeof(VoicePhrase));
    ASSERT(out->phrases);
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < n; i++) {
        Str action = json_str(o->members[i].value, S(""));
        Str phrase = o->members[i].key;
        if (!action.len || action.len > 120 || phrase.len > 200) continue;
        bool has_text = str_ends_with(str_trim(phrase), S("{text}"));
        if (has_text) phrase = str_sub(str_trim(phrase), 0, str_trim(phrase).len - 6);
        Str norm = voice_normalize(scratch.arena, phrase, NULL);
        if (!norm.len) continue;
        VoicePhrase *p = &out->phrases[out->phrase_count++];
        p->phrase = strndup(norm.ptr, norm.len);
        p->action = strndup(action.ptr, action.len);
        ASSERT(p->phrase && p->action);
        p->has_text = has_text;
    }
    scratch_end(scratch);
}

enum { ROW_SILENCE = 11, ROW_MAX_SECONDS = 12 };
// clang-format off
static const SettingRow k_voice_rows[] = {
    {"voice.enabled", "Voice input", NULL, "Dictation and spoken commands", 0, 0, SETTING_BOOL, 0},
    {"voice.engine", "Voice input", "whisper|api", "whisper-server on this machine, or a transcription API", 0, 0, SETTING_ENUM, 0},
    {"voice.model", "Voice input", "tiny|base|base.en|small|small.en|large-v3-turbo-q5_0", "The Whisper model, downloaded on first use", 0, 0, SETTING_ENUM, 0},
    {"voice.language", "Voice input", NULL, "The language spoken: auto, or a code such as en", 0, 0, SETTING_STRING, 0},
    {"voice.models", "Voice input", NULL, "A model for some languages, by their codes", 0, 0, SETTING_OBJECT, 0},
    {"voice.download", "Voice input", NULL, "Download or build what is missing", 0, 0, SETTING_BOOL, 0},
    {"voice.server_path", "Voice input", NULL, "A whisper-server of your own", 0, 0, SETTING_STRING, 0},
    {"voice.model_path", "Voice input", NULL, "A ggml model of your own", 0, 0, SETTING_STRING, 0},
    {"voice.api_url", "Voice input", NULL, "The transcription API: https://, or http:// on this machine", 0, 0, SETTING_STRING, 0},
    {"voice.api_model", "Voice input", NULL, "The model name sent to the API", 0, 0, SETTING_STRING, 0},
    {"voice.api_key_env", "Voice input", NULL, "The environment variable that holds the API's key", 0, 0, SETTING_STRING, 0},
    {"voice.silence_ms", "Voice input", NULL, "Milliseconds of silence that end a recording; 0 for a key only", 0, 10000, SETTING_NUMBER, SETTING_INTEGER},
    {"voice.max_seconds", "Voice input", NULL, "The longest recording, in seconds", 5, VOICE_MAX_SECONDS, SETTING_NUMBER, SETTING_INTEGER},
    {"voice.fallback", "Voice input", "palette|agent|none", "Where a command nobody knows goes", 0, 0, SETTING_ENUM, 0},
    {"voice.vocabulary", "Voice input", NULL, "Names near the cursor sent as a hint", 0, 0, SETTING_BOOL, 0},
    {"voice.microphone", "Voice input", NULL, "A recording device by name; empty for the system's", 0, 0, SETTING_STRING, 0},
    {"voice.commands", "Voice input", NULL, "Phrases of your own and the actions they run", 0, 0, SETTING_OBJECT, 0},
};
// clang-format on

const SettingRow *voice_settings_schema(u32 *count) {
    *count = ARRAY_LEN(k_voice_rows);
    return k_voice_rows;
}

void voice_settings_parse(const JsonValue *o, VoiceSettings *out) {
    *out = (VoiceSettings){.engine = VOICE_ENGINE_WHISPER,
                           .download = true,
                           .silence_ms = 1200,
                           .max_seconds = 60,
                           .fallback = VOICE_FALLBACK_PALETTE,
                           .vocabulary = true};
    snprintf(out->model, sizeof out->model, "base");
    snprintf(out->language, sizeof out->language, "auto");
    snprintf(out->api_model, sizeof out->api_model, "whisper-1");
    if (!o || o->type != JSON_OBJECT) return;
    out->enabled = json_bool(json_get(o, "enabled"), false);
    Str engine = json_str(json_get(o, "engine"), S("whisper"));
    if (str_eq(engine, S("api")))
        out->engine = VOICE_ENGINE_API;
    else if (!str_eq(engine, S("whisper")))
        snprintf(out->error, sizeof out->error, "\"engine\" is \"whisper\" or \"api\"");
    copy_str(out->model, sizeof out->model, json_str(json_get(o, "model"), S("base")));
    Str language = json_str(json_get(o, "language"), S("auto"));
    if (language_ok(language))
        copy_str(out->language, sizeof out->language, language);
    else
        snprintf(out->error, sizeof out->error,
                 "\"language\" is \"auto\" or a code of two letters such as \"en\"");
    out->download = json_bool(json_get(o, "download"), true);
    copy_str(out->server_path, sizeof out->server_path,
             json_str(json_get(o, "server_path"), S("")));
    copy_str(out->model_path, sizeof out->model_path, json_str(json_get(o, "model_path"), S("")));
    Str url = json_str(json_get(o, "api_url"), S(""));
    copy_str(out->api_url, sizeof out->api_url, url);
    copy_str(out->api_model, sizeof out->api_model,
             json_str(json_get(o, "api_model"), S("whisper-1")));
    Str key_env = json_str(json_get(o, "api_key_env"), S(""));
    copy_str(out->api_key_env, sizeof out->api_key_env, key_env);
    out->silence_ms = (u32)setting_clamp(&k_voice_rows[ROW_SILENCE],
                                         json_num(json_get(o, "silence_ms"), 1200), NULL);
    out->max_seconds = (u32)setting_clamp(&k_voice_rows[ROW_MAX_SECONDS],
                                          json_num(json_get(o, "max_seconds"), 60), NULL);
    Str fallback = json_str(json_get(o, "fallback"), S("palette"));
    if (str_eq(fallback, S("agent")))
        out->fallback = VOICE_FALLBACK_AGENT;
    else if (str_eq(fallback, S("none")))
        out->fallback = VOICE_FALLBACK_NONE;
    else if (!str_eq(fallback, S("palette")))
        snprintf(out->error, sizeof out->error,
                 "\"fallback\" is \"palette\", \"agent\" or \"none\"");
    out->vocabulary = json_bool(json_get(o, "vocabulary"), true);
    Str microphone = json_str(json_get(o, "microphone"), S(""));
    if (microphone.len < sizeof out->microphone)
        copy_str(out->microphone, sizeof out->microphone, microphone);
    else
        snprintf(out->error, sizeof out->error, "\"microphone\" is the name of a device");
    parse_phrases(json_get(o, "commands"), out);
    const JsonValue *models = json_get(o, "models");
    if (models && models->type != JSON_OBJECT)
        snprintf(out->error, sizeof out->error, "\"models\" is {\"language\": \"model\"}");
    for (u32 i = 0; models && models->type == JSON_OBJECT && i < models->member_count; i++) {
        Str code = models->members[i].key, name = json_str(models->members[i].value, S(""));
        if (str_eq(code, S("auto")) || !language_ok(code)) {
            snprintf(out->error, sizeof out->error,
                     "\"models\" takes languages as codes such as \"it\", not \"%.*s\"",
                     (int)MIN(code.len, 20), code.ptr);
        } else if (!voice_model_find(name)) {
            snprintf(out->error, sizeof out->error, "\"models\": there is no model \"%.*s\"",
                     (int)MIN(name.len, 40), name.ptr);
        } else if (out->language_model_count == VOICE_LANGUAGE_MODELS) {
            snprintf(out->error, sizeof out->error, "\"models\" has more than %d languages",
                     VOICE_LANGUAGE_MODELS);
        } else {
            VoiceLanguageModel *m = &out->language_models[out->language_model_count++];
            copy_str(m->language, sizeof m->language, code);
            copy_str(m->model, sizeof m->model, name);
        }
    }

    if (out->engine == VOICE_ENGINE_WHISPER && !out->model_path[0] &&
        !voice_model_find(str_from_cstr(out->model)))
        snprintf(out->error, sizeof out->error, "there is no model \"%s\"", out->model);
    if (out->engine == VOICE_ENGINE_API) {
        if (!url.len)
            snprintf(out->error, sizeof out->error, "\"engine\": \"api\" needs \"api_url\"");
        else if (url.len >= sizeof out->api_url || !url_allowed(url))
            snprintf(out->error, sizeof out->error,
                     "\"api_url\" must be https://, or http:// on this machine");
        if (!env_name_ok(key_env) || key_env.len >= sizeof out->api_key_env)
            snprintf(out->error, sizeof out->error, "\"api_key_env\" is the name of a variable");
    }
    if (out->error[0]) out->enabled = false;
}

static void write_key_str(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(value));
}

void voice_settings_write(JsonWriter *w, const VoiceSettings *s) {
    json_key(w, "enabled");
    json_write_bool(w, s->enabled);
    write_key_str(w, "engine", s->engine == VOICE_ENGINE_API ? "api" : "whisper");
    write_key_str(w, "model", s->model);
    write_key_str(w, "language", s->language);
    json_key(w, "models");
    json_begin_object(w);
    for (u32 i = 0; i < s->language_model_count; i++)
        write_key_str(w, s->language_models[i].language, s->language_models[i].model);
    json_end_object(w);
    json_key(w, "download");
    json_write_bool(w, s->download);
    write_key_str(w, "server_path", s->server_path);
    write_key_str(w, "model_path", s->model_path);
    write_key_str(w, "api_url", s->api_url);
    write_key_str(w, "api_model", s->api_model);
    write_key_str(w, "api_key_env", s->api_key_env);
    json_key(w, "silence_ms");
    json_write_int(w, s->silence_ms);
    json_key(w, "max_seconds");
    json_write_int(w, s->max_seconds);
    static const char *const fallbacks[] = {"palette", "agent", "none"};
    write_key_str(w, "fallback", fallbacks[s->fallback < 3 ? s->fallback : 0]);
    json_key(w, "vocabulary");
    json_write_bool(w, s->vocabulary);
    write_key_str(w, "microphone", s->microphone);
    // A phrase is kept normalised, without the "{text}" that ends it.
    json_key(w, "commands");
    json_begin_object(w);
    for (u32 i = 0; i < s->phrase_count; i++) {
        char phrase[256];
        snprintf(phrase, sizeof phrase, "%s%s", s->phrases[i].phrase,
                 s->phrases[i].has_text ? " {text}" : "");
        write_key_str(w, phrase, s->phrases[i].action);
    }
    json_end_object(w);
}

void voice_settings_free(VoiceSettings *s) {
    for (u32 i = 0; i < s->phrase_count; i++) {
        free(s->phrases[i].phrase);
        free(s->phrases[i].action);
    }
    free(s->phrases);
    s->phrases = NULL;
    s->phrase_count = 0;
}

const char *voice_model_for(const VoiceSettings *s, const char *language) {
    for (u32 i = 0; i < s->language_model_count; i++)
        if (!strcmp(s->language_models[i].language, language)) return s->language_models[i].model;
    return s->model;
}

bool voice_settings_same_server(const VoiceSettings *a, const VoiceSettings *b) {
    if (a->language_model_count != b->language_model_count ||
        memcmp(a->language_models, b->language_models,
               a->language_model_count * sizeof *a->language_models) != 0)
        return false;
    return a->enabled == b->enabled && a->engine == b->engine && !strcmp(a->model, b->model) &&
           !strcmp(a->language, b->language) && a->download == b->download &&
           !strcmp(a->server_path, b->server_path) && !strcmp(a->model_path, b->model_path) &&
           !strcmp(a->error, b->error);
}
