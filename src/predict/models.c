// The models Wye knows, the builds of llama-server it downloads, and the settings.
#include "predict/predict.h"

#include "net/http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HF "https://huggingface.co/"
#define GH "https://github.com/ggml-org/llama.cpp/releases/download/" PREDICT_SERVER_VERSION "/"

static const PredictModel k_models[] = {
    {"zeta-2.1", "zeta-2.1.Q4_K_M.gguf",
     HF "mradermacher/zeta-2.1-GGUF/resolve/8c2528af755e2a640232eb25e7991cd812e04b07/"
        "zeta-2.1.Q4_K_M.gguf",
     "f031e71d3a467f23457964f7168b9158189a91231efc28cc8b91e6ea473dd71b", 5071410080ull,
     PREDICT_ZETA2_1, 1000, 150, "5.1 GB", "2-5 s on an M1 Pro (estimated)",
     "the larger model; for fast machines with 32 GB"},
    {"sweep-1.5b", "sweep-next-edit-1.5b.q8_0.v2.gguf",
     HF "sweepai/sweep-next-edit-1.5B/resolve/409016591c6c1a94f545f22328a85a3516118f34/"
        "sweep-next-edit-1.5b.q8_0.v2.gguf",
     "1321ea5e5d7529e60f9770c6a0b3a965f89542d16cf4ae51bab267f6a88150da", 1537269856ull,
     PREDICT_SWEEP, 2000, 75, "1.5 GB", "0.5-0.7 s on an M1 Pro", "small and quick"},
};

static const PredictServerBuild k_builds[] = {
    {"Darwin", "arm64", "llama-" PREDICT_SERVER_VERSION "-bin-macos-arm64.tar.gz",
     GH "llama-" PREDICT_SERVER_VERSION "-bin-macos-arm64.tar.gz",
     "3eca6041c3a4e1a42c56136c34b88c55f5dc52028b8947f3e688548de1d7b1c9"},
    {"Darwin", "x86_64", "llama-" PREDICT_SERVER_VERSION "-bin-macos-x64.tar.gz",
     GH "llama-" PREDICT_SERVER_VERSION "-bin-macos-x64.tar.gz",
     "3c8fd1a9910907f13bb47481499222bad2ad47d23772347cb1c16663ace83a0f"},
    {"Linux", "x86_64", "llama-" PREDICT_SERVER_VERSION "-bin-ubuntu-vulkan-x64.tar.gz",
     GH "llama-" PREDICT_SERVER_VERSION "-bin-ubuntu-vulkan-x64.tar.gz",
     "0c594d3959fc30b3bec61f7a6a488552bc78d97f3793ebd9e96400a4c168381a"},
    {"Linux", "aarch64", "llama-" PREDICT_SERVER_VERSION "-bin-ubuntu-vulkan-arm64.tar.gz",
     GH "llama-" PREDICT_SERVER_VERSION "-bin-ubuntu-vulkan-arm64.tar.gz",
     "de471cf4f19b56cf41e08ea224ab821977a5d04073e493719e1b37fea0148611"},
};

u32 predict_model_count(void) {
    return ARRAY_LEN(k_models);
}

const PredictModel *predict_model_at(u32 index) {
    return index < ARRAY_LEN(k_models) ? &k_models[index] : NULL;
}

const PredictModel *predict_model_find(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_models); i++)
        if (str_eq(name, str_from_cstr(k_models[i].name))) return &k_models[i];
    return NULL;
}

const PredictServerBuild *predict_server_build(const char *system, const char *machine) {
    for (usize i = 0; i < ARRAY_LEN(k_builds); i++)
        if (!strcmp(system, k_builds[i].system) && !strcmp(machine, k_builds[i].machine))
            return &k_builds[i];
    return NULL;
}

// --- settings -----------------------------------------------------------------------------

static void copy_str(char *out, usize cap, Str s) {
    snprintf(out, cap, "%.*s", (int)MIN(s.len, cap - 1), s.ptr ? s.ptr : "");
}

static char **string_list(const JsonValue *v, u32 *count) {
    *count = 0;
    if (!v || v->type != JSON_ARRAY || !v->item_count) return NULL;
    u32 n = MIN(v->item_count, 256);
    char **list = calloc(n, sizeof(char *));
    ASSERT(list);
    for (u32 i = 0; i < n; i++) {
        Str s = json_str(v->items[i], S(""));
        if (!s.len || s.len > 512) continue;
        list[*count] = strndup(s.ptr, s.len);
        ASSERT(list[*count]);
        (*count)++;
    }
    return list;
}

static char **default_globs(u32 *count) {
    static const char *const globs[] = {"**/.env*", "**/*.pem", "**/*.key"};
    char **list = calloc(ARRAY_LEN(globs), sizeof(char *));
    ASSERT(list);
    for (usize i = 0; i < ARRAY_LEN(globs); i++) list[i] = strdup(globs[i]);
    *count = ARRAY_LEN(globs);
    return list;
}

enum { ROW_PROMPT_TOKENS = 8, ROW_DEBOUNCE = 9 };
// clang-format off
static const SettingRow k_predict_rows[] = {
    {"edit_predictions.enabled", "Edit predictions", NULL, "A model on this machine proposes the next edit; it is downloaded first", 0, 0, SETTING_BOOL, 0},
    {"edit_predictions.mode", "Edit predictions", "eager|subtle", "Shown at once, or while Alt is held", 0, 0, SETTING_ENUM, 0},
    {"edit_predictions.model", "Edit predictions", "zeta-2.1|sweep-1.5b|custom", "The model; custom reads the settings below", 0, 0, SETTING_ENUM, 0},
    {"edit_predictions.download", "Edit predictions", NULL, "Download what is missing; off uses only what is there", 0, 0, SETTING_BOOL, 0},
    {"edit_predictions.server_path", "Edit predictions", NULL, "A llama-server of your own; empty for the download", 0, 0, SETTING_STRING, 0},
    {"edit_predictions.disabled_languages", "Edit predictions", NULL, "Languages whose files are never sent to the model", 0, 0, SETTING_STRINGS, 0},
    {"edit_predictions.disabled_globs", "Edit predictions", NULL, "Paths never sent to the model", 0, 0, SETTING_STRINGS, 0},
    {"edit_predictions.custom.prompt_format", "Edit predictions", "sweep|zeta2_1", "The prompt a custom model takes", 0, 0, SETTING_ENUM, 0},
    {"edit_predictions.custom.max_prompt_tokens", "Edit predictions", NULL, "The longest prompt of a custom model, in tokens", 200, 16000, SETTING_NUMBER, SETTING_INTEGER},
    {"edit_predictions.custom.debounce_ms", "Edit predictions", NULL, "Milliseconds of typing a custom model waits for", 0, 5000, SETTING_NUMBER, SETTING_INTEGER},
    {"edit_predictions.custom.model_path", "Edit predictions", NULL, "A GGUF file that Wye serves", 0, 0, SETTING_STRING, 0},
    {"edit_predictions.custom.api_url", "Edit predictions", NULL, "Or a server already running on this machine", 0, 0, SETTING_STRING, 0},
    {"edit_predictions.custom.model", "Edit predictions", NULL, "The name of the model sent to that server", 0, 0, SETTING_STRING, 0},
};
// clang-format on

const SettingRow *predict_settings_schema(u32 *count) {
    *count = ARRAY_LEN(k_predict_rows);
    return k_predict_rows;
}

void predict_settings_parse(const JsonValue *o, PredictSettings *out) {
    *out = (PredictSettings){.download = true,
                             .custom_format = PREDICT_SWEEP,
                             .custom_max_prompt_tokens = 2000,
                             .custom_debounce_ms = 75};
    snprintf(out->model, sizeof out->model, "zeta-2.1");
    if (!o || o->type != JSON_OBJECT) {
        out->disabled_globs = default_globs(&out->glob_count);
        return;
    }
    out->enabled = json_bool(json_get(o, "enabled"), false);
    Str mode = json_str(json_get(o, "mode"), S("eager"));
    out->subtle = str_eq(mode, S("subtle"));
    if (!out->subtle && !str_eq(mode, S("eager")))
        snprintf(out->error, sizeof out->error, "\"mode\" is \"eager\" or \"subtle\"");
    copy_str(out->model, sizeof out->model, json_str(json_get(o, "model"), S("zeta-2.1")));
    out->download = json_bool(json_get(o, "download"), true);
    copy_str(out->server_path, sizeof out->server_path,
             json_str(json_get(o, "server_path"), S("")));
    out->disabled_languages = string_list(json_get(o, "disabled_languages"), &out->language_count);
    const JsonValue *globs = json_get(o, "disabled_globs");
    out->disabled_globs = globs && globs->type == JSON_ARRAY ? string_list(globs, &out->glob_count)
                                                             : default_globs(&out->glob_count);
    bool custom = !strcmp(out->model, "custom");
    if (!custom && !predict_model_find(str_from_cstr(out->model)))
        snprintf(out->error, sizeof out->error, "there is no model \"%s\"", out->model);
    const JsonValue *c = json_get(o, "custom");
    if (custom && (!c || c->type != JSON_OBJECT)) {
        snprintf(out->error, sizeof out->error, "\"model\": \"custom\" needs a \"custom\" object");
    } else if (custom) {
        Str format = json_str(json_get(c, "prompt_format"), S("sweep"));
        if (!predict_format_parse(format, &out->custom_format))
            snprintf(out->error, sizeof out->error,
                     "\"prompt_format\" is \"sweep\" or \"zeta2_1\"");
        out->custom_max_prompt_tokens =
            (u32)setting_clamp(&k_predict_rows[ROW_PROMPT_TOKENS],
                               json_num(json_get(c, "max_prompt_tokens"), 2000), NULL);
        out->custom_debounce_ms = (u32)setting_clamp(
            &k_predict_rows[ROW_DEBOUNCE], json_num(json_get(c, "debounce_ms"), 75), NULL);
        copy_str(out->custom_model_path, sizeof out->custom_model_path,
                 json_str(json_get(c, "model_path"), S("")));
        Str url = json_str(json_get(c, "api_url"), S(""));
        while (url.len && url.ptr[url.len - 1] == '/') url.len--;
        copy_str(out->custom_api_url, sizeof out->custom_api_url, url);
        copy_str(out->custom_model, sizeof out->custom_model,
                 json_str(json_get(c, "model"), S("")));
        bool path = out->custom_model_path[0], api = out->custom_api_url[0];
        if (path == api)
            snprintf(out->error, sizeof out->error,
                     "\"custom\" needs \"model_path\" or \"api_url\", one of the two");
        else if (api && (url.len >= sizeof out->custom_api_url || !predict_url_is_loopback(url)))
            snprintf(out->error, sizeof out->error,
                     "\"api_url\" must be http:// on this machine (127.0.0.1 or localhost)");
    }
    if (out->error[0]) out->enabled = false;
}

static void write_list(JsonWriter *w, const char *key, char **list, u32 count) {
    json_key(w, key);
    json_begin_array(w);
    for (u32 i = 0; i < count; i++) json_write_str(w, str_from_cstr(list[i]));
    json_end_array(w);
}

void predict_settings_write(JsonWriter *w, const PredictSettings *s) {
    json_key(w, "enabled");
    json_write_bool(w, s->enabled);
    json_key(w, "mode");
    json_write_str(w, s->subtle ? S("subtle") : S("eager"));
    json_key(w, "model");
    json_write_str(w, str_from_cstr(s->model));
    json_key(w, "download");
    json_write_bool(w, s->download);
    json_key(w, "server_path");
    json_write_str(w, str_from_cstr(s->server_path));
    write_list(w, "disabled_languages", s->disabled_languages, s->language_count);
    write_list(w, "disabled_globs", s->disabled_globs, s->glob_count);
    json_key(w, "custom");
    json_begin_object(w);
    json_key(w, "prompt_format");
    json_write_str(w, str_from_cstr(predict_format_name(s->custom_format)));
    json_key(w, "max_prompt_tokens");
    json_write_int(w, s->custom_max_prompt_tokens);
    json_key(w, "debounce_ms");
    json_write_int(w, s->custom_debounce_ms);
    json_key(w, "model_path");
    json_write_str(w, str_from_cstr(s->custom_model_path));
    json_key(w, "api_url");
    json_write_str(w, str_from_cstr(s->custom_api_url));
    json_key(w, "model");
    json_write_str(w, str_from_cstr(s->custom_model));
    json_end_object(w);
}

void predict_settings_free(PredictSettings *s) {
    for (u32 i = 0; i < s->language_count; i++) free(s->disabled_languages[i]);
    for (u32 i = 0; i < s->glob_count; i++) free(s->disabled_globs[i]);
    free(s->disabled_languages);
    free(s->disabled_globs);
    s->disabled_languages = s->disabled_globs = NULL;
    s->language_count = s->glob_count = 0;
}

static bool same_list(char **a, u32 an, char **b, u32 bn) {
    if (an != bn) return false;
    for (u32 i = 0; i < an; i++)
        if (strcmp(a[i], b[i]) != 0) return false;
    return true;
}

bool predict_settings_same(const PredictSettings *a, const PredictSettings *b) {
    return a->enabled == b->enabled && a->subtle == b->subtle && !strcmp(a->model, b->model) &&
           a->download == b->download && !strcmp(a->server_path, b->server_path) &&
           a->custom_format == b->custom_format &&
           a->custom_max_prompt_tokens == b->custom_max_prompt_tokens &&
           a->custom_debounce_ms == b->custom_debounce_ms &&
           !strcmp(a->custom_model_path, b->custom_model_path) &&
           !strcmp(a->custom_api_url, b->custom_api_url) &&
           !strcmp(a->custom_model, b->custom_model) && !strcmp(a->error, b->error) &&
           same_list(a->disabled_languages, a->language_count, b->disabled_languages,
                     b->language_count) &&
           same_list(a->disabled_globs, a->glob_count, b->disabled_globs, b->glob_count);
}

static bool glob_here(Str g, Str p) {
    usize gi = 0, pi = 0;
    while (gi < g.len) {
        if (g.ptr[gi] == '*') {
            bool deep = gi + 1 < g.len && g.ptr[gi + 1] == '*';
            usize next = gi + (deep ? 2 : 1);
            // "**/" also stands for no folder at all.
            if (deep && next < g.len && g.ptr[next] == '/') {
                if (glob_here(str_sub(g, next + 1, g.len), str_sub(p, pi, p.len))) return true;
            }
            Str rest = str_sub(g, next, g.len);
            for (usize k = pi;; k++) {
                if (glob_here(rest, str_sub(p, k, p.len))) return true;
                if (k >= p.len || (!deep && p.ptr[k] == '/')) return false;
            }
        }
        if (pi >= p.len) return false;
        if (g.ptr[gi] == '?' ? p.ptr[pi] == '/' : g.ptr[gi] != p.ptr[pi]) return false;
        gi++;
        pi++;
    }
    return pi == p.len;
}

bool predict_glob_match(Str glob, Str path) {
    if (glob.len > 512 || path.len > 4096) return false;
    return glob_here(glob, path);
}

bool predict_settings_allow(const PredictSettings *s, Str language, Str path) {
    for (u32 i = 0; i < s->language_count; i++)
        if (str_eq(language, str_from_cstr(s->disabled_languages[i]))) return false;
    for (u32 i = 0; i < s->glob_count; i++)
        if (predict_glob_match(str_from_cstr(s->disabled_globs[i]), path)) return false;
    return true;
}

bool predict_url_is_loopback(Str url) {
    HttpUrl u;
    if (!http_parse_url(url, &u) || u.https) return false;
    if (strcmp(u.path, "/") != 0) return false; // a base address, without a path
    if (!strcmp(u.host, "localhost") || !strcmp(u.host, "::1") || !strcmp(u.host, "[::1]"))
        return true;
    // 127.0.0.0/8, written in full: four numbers.
    unsigned a, b, c, d;
    char tail;
    return sscanf(u.host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 && a == 127 && b < 256 &&
           c < 256 && d < 256;
}
