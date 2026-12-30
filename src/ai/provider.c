#include "ai/provider.h"

#include "ai/gemini.h"

#include "platform/os.h"

#include "base/arena.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

// The version of the Messages API these requests are written for.
#define ANTHROPIC_VERSION "2026-10-21"
// Lets the service answer with another model when its safeguards decline one.
#define ANTHROPIC_FALLBACK_BETA "server-side-fallback-2026-07-01"

// --- configuration ---------------------------------------------------------------------

static void copy(char *out, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    memcpy(out, s.ptr, n);
    out[n] = 0;
}

void ai_config_default(AiConfig *c) {
    char *key = c->api_key, *image_key = c->image_api_key;
    *c = (AiConfig){.provider = AI_ANTHROPIC,
                    .refusal_fallback = true,
                    .max_tokens = 64000,
                    .compact_at = 80,
                    .notify = true,
                    .notify_sound = AI_SOUND_NEVER};
    c->api_key = key;
    c->image_api_key = image_key;
    snprintf(c->image_aspect_ratio, sizeof c->image_aspect_ratio, "1:1");
    snprintf(c->model, sizeof c->model, "claude-fable-5-2");
    snprintf(c->completion_model, sizeof c->completion_model, "claude-haiku-5-5");
    snprintf(c->base_url, sizeof c->base_url, "https://api.anthropic.com");
    snprintf(c->api_key_env, sizeof c->api_key_env, "ANTHROPIC_API_KEY");
}

static bool env_name_ok(const char *s) {
    if (!*s) return false;
    for (; *s; s++)
        if (!(*s == '_' || (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') ||
              (*s >= '0' && *s <= '9')))
            return false;
    return true;
}

enum { ROW_MAX_TOKENS = 7, ROW_CONTEXT_WINDOW = 8, ROW_COMPACT_AT = 9 };
// clang-format off
static const SettingRow k_ai_rows[] = {
    {"ai.provider", "AI agent", "anthropic|gemini|openai|openai-compatible|ollama", "Anthropic, Google's Gemini, or a server of chat completions", 0, 0, SETTING_ENUM, 0},
    {"ai.model", "AI agent", NULL, "The model of the agent", 0, 0, SETTING_STRING, 0},
    {"ai.completion_model", "AI agent", NULL, "The model of inline completions", 0, 0, SETTING_STRING, 0},
    {"ai.base_url", "AI agent", NULL, "Where the provider's API is", 0, 0, SETTING_STRING, 0},
    {"ai.api_key_env", "AI agent", NULL, "The environment variable the key is read from, and nothing else", 0, 0, SETTING_STRING, 0},
    {"ai.effort", "AI agent", "|low|medium|high|xhigh|max", "How hard the model thinks (reasoning); empty for its default", 0, 0, SETTING_ENUM, 0},
    {"ai.refusal_fallback", "AI agent", NULL, "A refused answer is asked again of another model", 0, 0, SETTING_BOOL, 0},
    {"ai.max_tokens", "AI agent", NULL, "The longest answer, in tokens; a value outside keeps the default", 256, 128000, SETTING_NUMBER, SETTING_INTEGER | SETTING_IGNORE},
    {"ai.context_window", "AI agent", NULL, "The tokens the model can read; 0 for its provider's usual", 1000, 10000000, SETTING_NUMBER, SETTING_INTEGER | SETTING_ZERO},
    {"ai.compact_at", "AI agent", NULL, "A thread is compacted by itself past this share of the context window, in percent; 0 for never", 10, 95, SETTING_NUMBER, SETTING_INTEGER | SETTING_ZERO},
    {"ai.notify", "AI agent", NULL, "A notification when a thread finishes or asks, the window not active", 0, 0, SETTING_BOOL, 0},
    {"ai.notify_sound", "AI agent", "never|when_hidden|always", "When that notification makes a sound", 0, 0, SETTING_ENUM, 0},
    {"ai.mcp_tool_loading", "AI agent", "auto|all|on_demand", "MCP servers' tools sent whole, or loaded by the model when it needs them", 0, 0, SETTING_ENUM, 0},
    {"ai.mcp_apps", "AI agent", "link|open|off", "MCP Apps: a link to the view in the thread, the view opened in the browser, or none", 0, 0, SETTING_ENUM, 0},
    {"ai.image_provider", "AI agent", "none|gemini|openai", "Who makes the pictures of the generate_image tool", 0, 0, SETTING_ENUM, 0},
    {"ai.image_model", "AI agent", NULL, "The model that makes pictures", 0, 0, SETTING_STRING, 0},
    {"ai.image_base_url", "AI agent", NULL, "Where the pictures' API is", 0, 0, SETTING_STRING, 0},
    {"ai.image_api_key_env", "AI agent", NULL, "The environment variable the pictures' key is read from", 0, 0, SETTING_STRING, 0},
    {"ai.image_aspect_ratio", "AI agent", "1:1|2:3|3:2|3:4|4:3|4:5|5:4|9:16|16:9|21:9", "The shape of a picture when the agent does not say", 0, 0, SETTING_ENUM, 0},
};
// clang-format on

bool ai_effort_valid(Str effort) {
    static const char *const k_levels[] = {AI_EFFORT_LEVELS};
    if (!effort.len) return true;
    for (usize i = 0; i < ARRAY_LEN(k_levels); i++)
        if (str_eq(effort, str_from_cstr(k_levels[i]))) return true;
    return false;
}

static const char *const k_aspect_ratios[] = {"1:1", "2:3", "3:2",  "3:4",  "4:3",
                                              "4:5", "5:4", "9:16", "16:9", "21:9"};

// A key from the environment variable `name`, or NULL; the one held before is wiped.
static void read_key(char **slot, const char *name) {
    if (*slot) memset(*slot, 0, strlen(*slot));
    free(*slot);
    *slot = NULL;
    const char *key = env_name_ok(name) ? getenv(name) : NULL;
    if (key && *key) {
        *slot = strdup(key);
        ASSERT(*slot);
    }
}

static void load_images(AiConfig *c, const JsonValue *ai) {
    Str provider = json_str(json_get(ai, "image_provider"), S("none"));
    c->image_provider = str_eq(provider, S("gemini"))   ? AI_IMAGE_GEMINI
                        : str_eq(provider, S("openai")) ? AI_IMAGE_OPENAI
                                                        : AI_IMAGE_NONE;
    if (c->image_provider == AI_IMAGE_GEMINI) {
        snprintf(c->image_model, sizeof c->image_model, "gemini-3.1-flash-image");
        snprintf(c->image_base_url, sizeof c->image_base_url, GEMINI_BASE_URL);
        // The agent's own key, when the agent talks to Gemini too.
        snprintf(c->image_api_key_env, sizeof c->image_api_key_env, "%s",
                 c->provider == AI_GEMINI ? c->api_key_env : "GEMINI_API_KEY");
    } else if (c->image_provider == AI_IMAGE_OPENAI) {
        snprintf(c->image_model, sizeof c->image_model, "gpt-image-2.6-flare");
        snprintf(c->image_base_url, sizeof c->image_base_url, "https://api.openai.com/v1");
        snprintf(c->image_api_key_env, sizeof c->image_api_key_env, "OPENAI_API_KEY");
    }
    Str v;
    if ((v = json_str(json_get(ai, "image_model"), S(""))).len)
        copy(c->image_model, sizeof c->image_model, v);
    if ((v = json_str(json_get(ai, "image_base_url"), S(""))).len) {
        while (v.len && v.ptr[v.len - 1] == '/') v.len--;
        copy(c->image_base_url, sizeof c->image_base_url, v);
    }
    if ((v = json_str(json_get(ai, "image_api_key_env"), S(""))).len)
        copy(c->image_api_key_env, sizeof c->image_api_key_env, v);
    Str ratio = json_str(json_get(ai, "image_aspect_ratio"), S("1:1"));
    snprintf(c->image_aspect_ratio, sizeof c->image_aspect_ratio, "1:1");
    for (usize i = 0; i < ARRAY_LEN(k_aspect_ratios); i++)
        if (str_eq(ratio, str_from_cstr(k_aspect_ratios[i])))
            snprintf(c->image_aspect_ratio, sizeof c->image_aspect_ratio, "%s", k_aspect_ratios[i]);
    read_key(&c->image_api_key, c->image_provider ? c->image_api_key_env : "");
}

const SettingRow *ai_settings_schema(u32 *count) {
    *count = ARRAY_LEN(k_ai_rows);
    return k_ai_rows;
}

void ai_config_load(AiConfig *c, const JsonValue *ai) {
    ai_config_default(c);
    Str provider = json_str(json_get(ai, "provider"), S("anthropic"));
    if (str_eq(provider, S("openai")) || str_eq(provider, S("openai-compatible")) ||
        str_eq(provider, S("ollama"))) {
        c->provider = AI_OPENAI;
        snprintf(c->base_url, sizeof c->base_url, "http://localhost:11434/v1");
        snprintf(c->api_key_env, sizeof c->api_key_env, "OPENAI_API_KEY");
        c->model[0] = c->completion_model[0] = 0; // a local server has its own names
        c->max_tokens = 8192;
    } else if (str_eq(provider, S("gemini"))) {
        c->provider = AI_GEMINI;
        snprintf(c->base_url, sizeof c->base_url, GEMINI_BASE_URL);
        snprintf(c->api_key_env, sizeof c->api_key_env, "GEMINI_API_KEY");
        snprintf(c->model, sizeof c->model, "gemini-3.8-flash");
        snprintf(c->completion_model, sizeof c->completion_model, "gemini-3.5-flash-lite");
    }
    Str s;
    if ((s = json_str(json_get(ai, "model"), S(""))).len) copy(c->model, sizeof c->model, s);
    if ((s = json_str(json_get(ai, "completion_model"), S(""))).len)
        copy(c->completion_model, sizeof c->completion_model, s);
    else if (c->provider == AI_OPENAI)
        snprintf(c->completion_model, sizeof c->completion_model, "%s", c->model);
    if ((s = json_str(json_get(ai, "base_url"), S(""))).len) {
        while (s.len && s.ptr[s.len - 1] == '/') s.len--;
        copy(c->base_url, sizeof c->base_url, s);
    }
    if ((s = json_str(json_get(ai, "api_key_env"), S(""))).len)
        copy(c->api_key_env, sizeof c->api_key_env, s);
    if ((s = json_str(json_get(ai, "effort"), S(""))).len && ai_effort_valid(s))
        copy(c->effort, sizeof c->effort, s);
    Str loading = json_str(json_get(ai, "mcp_tool_loading"), S("auto"));
    c->mcp_tool_loading = str_eq(loading, S("all"))         ? AI_MCP_LOAD_ALL
                          : str_eq(loading, S("on_demand")) ? AI_MCP_LOAD_ON_DEMAND
                                                            : AI_MCP_LOAD_AUTO;
    Str apps = json_str(json_get(ai, "mcp_apps"), S("link"));
    c->mcp_apps = str_eq(apps, S("open"))  ? AI_MCP_APPS_OPEN
                  : str_eq(apps, S("off")) ? AI_MCP_APPS_OFF
                                           : AI_MCP_APPS_LINK;
    c->refusal_fallback = json_bool(json_get(ai, "refusal_fallback"), true);
    const JsonValue *max = json_get(ai, "max_tokens");
    bool in_range = false;
    f64 tokens = max && max->type == JSON_NUMBER
                     ? setting_clamp(&k_ai_rows[ROW_MAX_TOKENS], max->number, &in_range)
                     : 0;
    if (in_range) c->max_tokens = (u32)tokens;
    const JsonValue *window = json_get(ai, "context_window"), *at = json_get(ai, "compact_at");
    if (window && window->type == JSON_NUMBER)
        c->context_window =
            (u32)setting_clamp(&k_ai_rows[ROW_CONTEXT_WINDOW], window->number, NULL);
    if (at && at->type == JSON_NUMBER)
        c->compact_at = (u8)setting_clamp(&k_ai_rows[ROW_COMPACT_AT], at->number, NULL);
    c->notify = json_bool(json_get(ai, "notify"), true);
    Str sound = json_str(json_get(ai, "notify_sound"), S(""));
    if (str_eq(sound, S("when_hidden"))) c->notify_sound = AI_SOUND_WHEN_HIDDEN;
    if (str_eq(sound, S("always"))) c->notify_sound = AI_SOUND_ALWAYS;
    // The keys: from the environment, and from nowhere else.
    read_key(&c->api_key, c->api_key_env);
    load_images(c, ai);
}

void ai_config_write(JsonWriter *w, const AiConfig *c) {
    json_key(w, "provider");
    json_write_str(w, c->provider == AI_OPENAI   ? S("openai")
                      : c->provider == AI_GEMINI ? S("gemini")
                                                 : S("anthropic"));
    json_key(w, "model");
    json_write_str(w, str_from_cstr(c->model));
    json_key(w, "completion_model");
    json_write_str(w, str_from_cstr(c->completion_model));
    json_key(w, "base_url");
    json_write_str(w, str_from_cstr(c->base_url));
    json_key(w, "api_key_env");
    json_write_str(w, str_from_cstr(c->api_key_env));
    json_key(w, "effort");
    json_write_str(w, str_from_cstr(c->effort));
    json_key(w, "refusal_fallback");
    json_write_bool(w, c->refusal_fallback);
    json_key(w, "max_tokens");
    json_write_int(w, c->max_tokens);
    json_key(w, "context_window");
    json_write_int(w, c->context_window);
    json_key(w, "compact_at");
    json_write_int(w, c->compact_at);
    json_key(w, "notify");
    json_write_bool(w, c->notify);
    static const char *const sounds[] = {"never", "when_hidden", "always"};
    json_key(w, "notify_sound");
    json_write_str(w, str_from_cstr(sounds[c->notify_sound < 3 ? c->notify_sound : 0]));
    static const char *const loadings[] = {"auto", "all", "on_demand"};
    json_key(w, "mcp_tool_loading");
    json_write_str(w, str_from_cstr(loadings[c->mcp_tool_loading < 3 ? c->mcp_tool_loading : 0]));
    static const char *const apps[] = {"link", "open", "off"};
    json_key(w, "mcp_apps");
    json_write_str(w, str_from_cstr(apps[c->mcp_apps < 3 ? c->mcp_apps : 0]));
    static const char *const images[] = {"none", "gemini", "openai"};
    json_key(w, "image_provider");
    json_write_str(w, str_from_cstr(images[c->image_provider < 3 ? c->image_provider : 0]));
    json_key(w, "image_model");
    json_write_str(w, str_from_cstr(c->image_model));
    json_key(w, "image_base_url");
    json_write_str(w, str_from_cstr(c->image_base_url));
    json_key(w, "image_api_key_env");
    json_write_str(w, str_from_cstr(c->image_api_key_env));
    json_key(w, "image_aspect_ratio");
    json_write_str(w, str_from_cstr(c->image_aspect_ratio));
}

void ai_config_free(AiConfig *c) {
    read_key(&c->api_key, "");
    read_key(&c->image_api_key, "");
}

bool ai_config_usable(const AiConfig *c) {
    HttpUrl url;
    if (!c->model[0] || !http_parse_url(str_from_cstr(c->base_url), &url)) return false;
    return c->provider == AI_OPENAI || c->api_key != NULL;
}

u64 ai_context_window(const AiConfig *c) {
    if (c->context_window) return c->context_window;
    return c->provider == AI_ANTHROPIC ? 200000 : c->provider == AI_GEMINI ? 1000000 : 0;
}

// --- blocks ----------------------------------------------------------------------------------

// --- conversations -----------------------------------------------------------------------

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

AiMessage *ai_add_message(AiConversation *c, bool assistant) {
    AiMessage m = {.assistant = assistant};
    array_push(&c->messages, m);
    return &array_last(&c->messages);
}

void ai_add_block(AiMessage *m, AiBlockKind kind, Str text, Str id, Str name, bool is_error) {
    AiBlock b = {kind, dup_str(text), dup_str(id), dup_str(name), is_error, NULL};
    array_push(&m->blocks, b);
}

void ai_block_set_signature(AiBlock *b, Str signature) {
    free(b->signature);
    b->signature = signature.len ? dup_str(signature) : NULL;
}

static void block_free(AiBlock *b) {
    free(b->text);
    free(b->id);
    free(b->name);
    free(b->signature);
}

void ai_message_free(AiMessage *m) {
    for (usize i = 0; i < m->blocks.len; i++) block_free(&m->blocks.items[i]);
    array_free(&m->blocks);
}

void ai_conversation_free(AiConversation *c) {
    for (usize i = 0; i < c->messages.len; i++) ai_message_free(&c->messages.items[i]);
    array_free(&c->messages);
    free(c->summary); // mutate: ignore (without it, a leak no test here sees)
    *c = (AiConversation){0};
}

void ai_conversation_set_summary(AiConversation *c, Str summary, usize summarised) {
    free(c->summary); // mutate: ignore (without it, a leak no test here sees)
    c->summary = summary.len ? dup_str(summary) : NULL;
    c->summarised = summary.len ? summarised : 0;
}

// A message of the person's that says `text`, before or after what `m` holds; in the arena.
static AiMessage with_text(Arena *arena, const AiMessage *m, Str text, bool before) {
    usize had = m ? m->blocks.len : 0;
    AiBlock *blocks = arena_alloc_n(arena, AiBlock, had + 1);
    if (had) memcpy(blocks + (before ? 1 : 0), m->blocks.items, had * sizeof *blocks);
    blocks[before ? 0 : had] =
        (AiBlock){.kind = AI_TEXT, .text = str_cstr(arena, text), .id = "", .name = ""};
    AiMessage out = {0};
    out.blocks.items = blocks;
    out.blocks.len = had + 1;
    return out;
}

AiConversation ai_conversation_view(const AiConversation *c, Arena *arena, usize upto, Str ask) {
    upto = MIN(upto, c->messages.len);
    usize from = c->summary ? MIN(c->summarised, upto) : 0;
    usize count = upto - from;
    // At most the summary before and the question after, each a message of its own.
    // mutate: ignore (room for more is the same, and the arena does not show room for less)
    AiMessage *items = arena_alloc_n(arena, AiMessage, count + 2); // mutate: ignore
    usize n = 0;
    if (c->summary) {
        bool joins = count && !c->messages.items[from].assistant;
        Str lead = str_fmt(arena,
                           AI_SUMMARY_LEAD " You wrote this summary of it, which stands in its "
                                           "place:]\n\n%s\n\n[End of the summary.%s]\n\n",
                           c->summary,
                           count || ask.len ? ""
                                            : " Go on with the work from where it leaves off, "
                                              "without asking the person to say again what it "
                                              "holds.");
        items[n++] = with_text(arena, joins ? &c->messages.items[from] : NULL, lead, true);
        if (joins) from++;
    }
    for (usize i = from; i < upto; i++) items[n++] = c->messages.items[i];
    if (ask.len) {
        if (n && !items[n - 1].assistant)
            items[n - 1] = with_text(arena, &items[n - 1], ask, false);
        else
            items[n++] = with_text(arena, NULL, ask, false); // mutate: ignore (alone: no order)
    }
    AiConversation view = {0};
    view.messages.items = items;
    view.messages.len = n;
    return view;
}

// --- requests ------------------------------------------------------------------------------

static bool starts(const char *s, const char *prefix) {
    return !strncmp(s, prefix, strlen(prefix));
}

// Models whose safeguards may decline a request and that the service can
// stand in for with another.
static bool wants_fallback(const AiConfig *c, const char *model) {
    return c->refusal_fallback && starts(c->base_url, "https://api.anthropic.com") &&
           (starts(model, "claude-fable-5-") || starts(model, "claude-opus-5") ||
            starts(model, "claude-sonnet-5-5"));
}

// A tool's input as an object, whatever was kept of it.
static void write_object(JsonWriter *w, const char *json) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, str_from_cstr(json), NULL);
    if (v && v->type == JSON_OBJECT) {
        json_write_value(w, v);
    } else {
        json_begin_object(w);
        json_end_object(w);
    }
    scratch_end(scratch);
}

static void anthropic_body(const AiRequest *r, JsonWriter *w) {
    const AiConfig *c = r->config;
    json_begin_object(w);
    json_key(w, "model");
    json_write_str(w, str_from_cstr(r->model));
    json_key(w, "max_tokens");
    json_write_int(w, r->max_tokens);
    json_key(w, "stream");
    json_write_bool(w, true);
    if (r->completion) {
        // A completion has to be there before the next key: no thinking where
        // the model lets it be turned off, and little of it elsewhere.
        if (starts(r->model, "claude-haiku-5")) {
            json_key(w, "thinking");
            json_write_raw(w, S("{\"type\":\"disabled\"}"));
            json_key(w, "output_config");
            json_write_raw(w, S("{\"effort\":\"low\"}"));
        }
    } else {
        // The conversation only grows: what was sent before is read from the cache.
        json_key(w, "cache_control");
        json_write_raw(w, S("{\"type\":\"ephemeral\"}"));
        if (c->effort[0]) {
            json_key(w, "output_config");
            json_begin_object(w);
            json_key(w, "effort");
            json_write_str(w, str_from_cstr(c->effort));
            json_end_object(w);
        }
        if (wants_fallback(c, r->model)) {
            json_key(w, "fallbacks");
            json_write_str(w, S("default"));
        }
    }
    if (r->system.len) {
        json_key(w, "system");
        json_write_str(w, r->system);
    }
    if (r->tool_count) {
        json_key(w, "tools");
        json_begin_array(w);
        for (u32 i = 0; i < r->tool_count; i++) {
            json_begin_object(w);
            json_key(w, "name");
            json_write_str(w, r->tools[i].name);
            json_key(w, "description");
            json_write_str(w, r->tools[i].description);
            // Inputs stream as they are written; they are validated here.
            json_key(w, "eager_input_streaming");
            json_write_bool(w, true);
            json_key(w, "input_schema");
            json_write_raw(w, r->tools[i].schema);
            json_end_object(w);
        }
        json_end_array(w);
    }
    json_key(w, "messages");
    json_begin_array(w);
    for (usize i = 0; i < r->conversation->messages.len; i++) {
        const AiMessage *m = &r->conversation->messages.items[i];
        json_begin_object(w);
        json_key(w, "role");
        json_write_str(w, m->assistant ? S("assistant") : S("user"));
        json_key(w, "content");
        json_begin_array(w);
        for (usize k = 0; k < m->blocks.len; k++) {
            const AiBlock *b = &m->blocks.items[k];
            if (b->kind == AI_OPAQUE) {
                json_write_raw(w, str_from_cstr(b->text));
                continue;
            }
            json_begin_object(w);
            json_key(w, "type");
            if (b->kind == AI_TEXT) {
                json_write_str(w, S("text"));
                json_key(w, "text");
                json_write_str(w, str_from_cstr(b->text));
            } else if (b->kind == AI_TOOL_USE) {
                json_write_str(w, S("tool_use"));
                json_key(w, "id");
                json_write_str(w, str_from_cstr(b->id));
                json_key(w, "name");
                json_write_str(w, str_from_cstr(b->name));
                json_key(w, "input");
                write_object(w, b->text);
            } else {
                json_write_str(w, S("tool_result"));
                json_key(w, "tool_use_id");
                json_write_str(w, str_from_cstr(b->id));
                json_key(w, "content");
                json_write_str(w, str_from_cstr(b->text));
                if (b->is_error) {
                    json_key(w, "is_error");
                    json_write_bool(w, true);
                }
            }
            json_end_object(w);
        }
        json_end_array(w);
        json_end_object(w);
    }
    json_end_array(w);
    json_end_object(w);
}

static void openai_message(JsonWriter *w, const char *role, Str content) {
    json_begin_object(w);
    json_key(w, "role");
    json_write_str(w, str_from_cstr(role));
    json_key(w, "content");
    json_write_str(w, content);
    json_end_object(w);
}

static void openai_body(const AiRequest *r, JsonWriter *w) {
    json_begin_object(w);
    json_key(w, "model");
    json_write_str(w, str_from_cstr(r->model));
    json_key(w, "stream");
    json_write_bool(w, true);
    // Without it a stream says nothing of the tokens it used.
    json_key(w, "stream_options");
    json_write_raw(w, S("{\"include_usage\":true}"));
    json_key(w, "max_tokens");
    json_write_int(w, r->max_tokens);
    if (!r->completion && r->config->effort[0]) {
        json_key(w, "reasoning_effort");
        json_write_str(w, str_from_cstr(r->config->effort));
    }
    if (r->tool_count) {
        json_key(w, "tools");
        json_begin_array(w);
        for (u32 i = 0; i < r->tool_count; i++) {
            json_begin_object(w);
            json_key(w, "type");
            json_write_str(w, S("function"));
            json_key(w, "function");
            json_begin_object(w);
            json_key(w, "name");
            json_write_str(w, r->tools[i].name);
            json_key(w, "description");
            json_write_str(w, r->tools[i].description);
            json_key(w, "parameters");
            json_write_raw(w, r->tools[i].schema);
            json_end_object(w);
            json_end_object(w);
        }
        json_end_array(w);
    }
    json_key(w, "messages");
    json_begin_array(w);
    if (r->system.len) openai_message(w, "system", r->system);
    for (usize i = 0; i < r->conversation->messages.len; i++) {
        const AiMessage *m = &r->conversation->messages.items[i];
        ByteBuf text = {0};
        u32 calls = 0;
        for (usize k = 0; k < m->blocks.len; k++) {
            const AiBlock *b = &m->blocks.items[k];
            if (b->kind == AI_TEXT) array_append(&text, (const u8 *)b->text, strlen(b->text));
            calls += b->kind == AI_TOOL_USE;
        }
        Str said = {(const char *)text.items, text.len};
        if (m->assistant) {
            json_begin_object(w);
            json_key(w, "role");
            json_write_str(w, S("assistant"));
            json_key(w, "content");
            json_write_str(w, said);
            if (calls) {
                json_key(w, "tool_calls");
                json_begin_array(w);
                for (usize k = 0; k < m->blocks.len; k++) {
                    const AiBlock *b = &m->blocks.items[k];
                    if (b->kind != AI_TOOL_USE) continue;
                    json_begin_object(w);
                    json_key(w, "id");
                    json_write_str(w, str_from_cstr(b->id));
                    json_key(w, "type");
                    json_write_str(w, S("function"));
                    json_key(w, "function");
                    json_begin_object(w);
                    json_key(w, "name");
                    json_write_str(w, str_from_cstr(b->name));
                    json_key(w, "arguments"); // a string that holds JSON
                    json_write_str(w, str_from_cstr(b->text));
                    json_end_object(w);
                    json_end_object(w);
                }
                json_end_array(w);
            }
            json_end_object(w);
        } else {
            // Results first, each a message of its own, then what the person wrote.
            for (usize k = 0; k < m->blocks.len; k++) {
                const AiBlock *b = &m->blocks.items[k];
                if (b->kind != AI_TOOL_RESULT) continue;
                json_begin_object(w);
                json_key(w, "role");
                json_write_str(w, S("tool"));
                json_key(w, "tool_call_id");
                json_write_str(w, str_from_cstr(b->id));
                json_key(w, "content");
                json_write_str(w, str_from_cstr(b->text));
                json_end_object(w);
            }
            if (said.len) openai_message(w, "user", said);
        }
        array_free(&text);
    }
    json_end_array(w);
    json_end_object(w);
}

void ai_build_body(const AiRequest *r, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    if (r->config->provider == AI_ANTHROPIC)
        anthropic_body(r, &w);
    else if (r->config->provider == AI_GEMINI)
        gemini_body(r, &w);
    else
        openai_body(r, &w);
}

Str ai_request_url(const AiConfig *c, const char *model, Arena *arena) {
    if (c->provider == AI_GEMINI) return gemini_url(c, model, arena);
    return str_fmt(arena, "%s%s", c->base_url,
                   c->provider == AI_ANTHROPIC ? "/v1/messages" : "/chat/completions");
}

u32 ai_request_headers(const AiConfig *c, const char *model, bool completion, Arena *arena,
                       HttpHeader *out, u32 max) {
    u32 n = 0;
    ASSERT(max >= 5);
    out[n++] = (HttpHeader){S("Content-Type"), S("application/json")};
    out[n++] = (HttpHeader){S("Accept"), S("text/event-stream")};
    if (c->provider == AI_ANTHROPIC) {
        out[n++] = (HttpHeader){S("anthropic-version"), S(ANTHROPIC_VERSION)};
        if (c->api_key) out[n++] = (HttpHeader){S("x-api-key"), str_from_cstr(c->api_key)};
        if (!completion && wants_fallback(c, model))
            out[n++] = (HttpHeader){S("anthropic-beta"), S(ANTHROPIC_FALLBACK_BETA)};
    } else if (c->provider == AI_GEMINI) {
        if (c->api_key) out[n++] = (HttpHeader){S("x-goog-api-key"), str_from_cstr(c->api_key)};
    } else if (c->api_key) {
        out[n++] = (HttpHeader){S("Authorization"), str_fmt(arena, "Bearer %s", c->api_key)};
    }
    return n;
}

// --- the answer ------------------------------------------------------------------------------

void model_stream_init(ModelStream *s, AiProvider provider) {
    *s = (ModelStream){.provider = provider};
    s->message.assistant = true;
}

static void partial_free(AiPartial *p) {
    array_free(&p->text);
    array_free(&p->extra);
    free(p->id);
    free(p->name);
}

void model_stream_free(ModelStream *s) {
    for (usize i = 0; i < s->partials.len; i++) partial_free(&s->partials.items[i]);
    array_free(&s->partials);
    ai_message_free(&s->message);
}

static void stream_error(ModelStream *s, Str why) {
    if (!s->error[0])
        snprintf(s->error, sizeof s->error, "%.*s", (int)MIN(why.len, sizeof s->error - 1),
                 why.ptr);
    if (!s->error[0]) snprintf(s->error, sizeof s->error, "the model reported an error");
    s->done = true;
}

// The partial block with this index, made on first use.
static AiPartial *partial_at(ModelStream *s, i64 index) {
    if (index < 0 || index >= AI_MAX_BLOCKS) return NULL;
    while (s->partials.len <= (usize)index) {
        AiPartial p = {0};
        array_push(&s->partials, p);
    }
    return &s->partials.items[index];
}

static void append(ByteBuf *out, Str s) {
    array_append(out, (const u8 *)s.ptr, s.len);
}

static Str buf_str(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static void set_name(char **slot, Str s, usize max) {
    free(*slot);
    *slot = dup_str(str_sub(s, 0, max));
}

#define RATE_PAUSE_NS 1500000000ull // longer gaps are not streaming

void rate_text(RateMeter *m, Str text, u64 now_ns) {
    if (!m->first_ns) {
        m->first_ns = m->last_ns = now_ns;
    } else if (now_ns > m->last_ns) {
        m->active_ns += MIN(now_ns - m->last_ns, RATE_PAUSE_NS);
        m->last_ns = now_ns;
    }
    for (usize i = 0; i < text.len; i++) m->chars += ((u8)text.ptr[i] & 0xc0) != 0x80;
}

f64 rate_value(const RateMeter *m, u64 tokens, bool *estimated) {
    f64 seconds = (f64)m->active_ns / 1e9;
    *estimated = tokens == 0;
    if (seconds < 0.25) return 0;
    // About four characters a token, for English and code.
    f64 n = tokens ? (f64)tokens : (f64)m->chars / 4.0;
    return n / seconds;
}

static void anthropic_event(ModelStream *s, const JsonValue *v) {
    Str type = json_str(json_get(v, "type"), S(""));
    if (str_eq(type, S("message_start"))) {
        s->input_tokens = (u64)MAX(json_int(json_path(v, "message.usage.input_tokens"), 0), 0);
        s->cache_read =
            (u64)MAX(json_int(json_path(v, "message.usage.cache_read_input_tokens"), 0), 0);
        s->cache_write =
            (u64)MAX(json_int(json_path(v, "message.usage.cache_creation_input_tokens"), 0), 0);
    } else if (str_eq(type, S("content_block_start"))) {
        AiPartial *p = partial_at(s, json_int(json_get(v, "index"), -1));
        const JsonValue *block = json_get(v, "content_block");
        if (!p || p->used || !block || block->type != JSON_OBJECT) {
            stream_error(s, S("malformed answer: a content block out of place"));
            return;
        }
        Str kind = json_str(json_get(block, "type"), S(""));
        partial_free(p);
        *p = (AiPartial){.open = true, .used = true};
        if (str_eq(kind, S("text"))) {
            p->kind = AI_TEXT;
            append(&p->text, json_str(json_get(block, "text"), S("")));
        } else if (str_eq(kind, S("tool_use"))) {
            p->kind = AI_TOOL_USE;
            set_name(&p->id, json_str(json_get(block, "id"), S("")), 256);
            set_name(&p->name, json_str(json_get(block, "name"), S("")), 128);
            if (s->on_tool) s->on_tool(s->user, str_from_cstr(p->name));
        } else if (str_eq(kind, S("thinking"))) {
            p->kind = AI_OPAQUE;
            p->thinking = true;
            set_name(&p->name, kind, 64);
            append(&p->text, json_str(json_get(block, "thinking"), S("")));
            append(&p->extra, json_str(json_get(block, "signature"), S("")));
        } else {
            // Something newer than this code: kept as it came.
            p->kind = AI_OPAQUE;
            set_name(&p->name, kind, 64);
            JsonWriter w = json_writer(&p->text);
            json_write_value(&w, block);
        }
    } else if (str_eq(type, S("content_block_delta"))) {
        i64 index = json_int(json_get(v, "index"), -1);
        AiPartial *p =
            index >= 0 && (usize)index < s->partials.len ? &s->partials.items[index] : NULL;
        const JsonValue *delta = json_get(v, "delta");
        Str kind = json_str(json_get(delta, "type"), S(""));
        // Every kind of delta is output: text, a tool's input, thinking.
        Str piece = json_str(json_get(delta, "text"), S(""));
        if (!piece.len) piece = json_str(json_get(delta, "partial_json"), S(""));
        if (!piece.len) piece = json_str(json_get(delta, "thinking"), S(""));
        rate_text(&s->meter, piece, os_now_ns());
        if (!p || !p->open) {
            stream_error(s, S("malformed answer: a delta without its block"));
        } else if (str_eq(kind, S("text_delta")) && p->kind == AI_TEXT) {
            Str text = json_str(json_get(delta, "text"), S(""));
            append(&p->text, text);
            if (s->on_text && text.len) s->on_text(s->user, text);
        } else if (str_eq(kind, S("input_json_delta")) && p->kind == AI_TOOL_USE) {
            append(&p->text, json_str(json_get(delta, "partial_json"), S("")));
        } else if (str_eq(kind, S("thinking_delta")) && p->thinking) {
            append(&p->text, json_str(json_get(delta, "thinking"), S("")));
        } else if (str_eq(kind, S("signature_delta")) && p->thinking) {
            append(&p->extra, json_str(json_get(delta, "signature"), S("")));
        }
    } else if (str_eq(type, S("content_block_stop"))) {
        i64 index = json_int(json_get(v, "index"), -1);
        if (index >= 0 && (usize)index < s->partials.len) s->partials.items[index].open = false;
    } else if (str_eq(type, S("message_delta"))) {
        Str reason = json_str(json_path(v, "delta.stop_reason"), S(""));
        if (reason.len) copy(s->stop_reason, sizeof s->stop_reason, reason);
        s->output_tokens = (u64)MAX(json_int(json_path(v, "usage.output_tokens"), 0), 0);
        // Later versions repeat the input here, final; take it when it is there.
        i64 input = json_int(json_path(v, "usage.input_tokens"), -1);
        if (input > 0) s->input_tokens = (u64)input;
    } else if (str_eq(type, S("message_stop"))) {
        s->done = true;
    } else if (str_eq(type, S("error"))) {
        ArenaMark scratch = scratch_begin(NULL);
        stream_error(s, str_fmt(scratch.arena, "%.*s: %.*s",
                                STR_ARG(json_str(json_path(v, "error.type"), S("error"))),
                                STR_ARG(json_str(json_path(v, "error.message"), S("")))));
        scratch_end(scratch);
    }
    // "ping" and kinds not known here mean nothing to us.
}

static void openai_event(ModelStream *s, const JsonValue *v) {
    const JsonValue *err = json_get(v, "error");
    if (err) {
        stream_error(s, json_str(json_get(err, "message"), json_str(err, S(""))));
        return;
    }
    const JsonValue *choice = json_at(json_get(v, "choices"), 0);
    const JsonValue *delta = json_get(choice, "delta");
    Str text = json_str(json_get(delta, "content"), S(""));
    if (delta) {
        Str thought = json_str(json_get(delta, "reasoning"), S(""));
        rate_text(&s->meter, text.len ? text : thought.len ? thought : S(" "), os_now_ns());
    }
    if (text.len) {
        // Slot 0 is the text; the tool calls follow by their own numbers.
        AiPartial *p = partial_at(s, 0);
        p->kind = AI_TEXT;
        append(&p->text, text);
        if (s->on_text) s->on_text(s->user, text);
    }
    const JsonValue *calls = json_get(delta, "tool_calls");
    for (u32 i = 0; calls && calls->type == JSON_ARRAY && i < calls->item_count; i++) {
        const JsonValue *call = calls->items[i];
        i64 index = json_int(json_get(call, "index"), i);
        // Bounded before it is added to: the number is the server's, as large as it likes.
        AiPartial *p = index >= 0 && index < AI_MAX_BLOCKS ? partial_at(s, index + 1) : NULL;
        if (!p) {
            stream_error(s, S("malformed answer: too many tool calls"));
            return;
        }
        bool fresh = p->kind != AI_TOOL_USE;
        p->kind = AI_TOOL_USE;
        Str id = json_str(json_get(call, "id"), S(""));
        Str name = json_str(json_path(call, "function.name"), S(""));
        if (id.len) set_name(&p->id, id, 256);
        if (name.len) {
            set_name(&p->name, name, 128);
            if (fresh && s->on_tool) s->on_tool(s->user, name);
        }
        append(&p->text, json_str(json_path(call, "function.arguments"), S("")));
    }
    Str reason = json_str(json_get(choice, "finish_reason"), S(""));
    if (reason.len)
        snprintf(s->stop_reason, sizeof s->stop_reason, "%s",
                 str_eq(reason, S("length"))       ? "max_tokens"
                 : str_eq(reason, S("tool_calls")) ? "tool_use"
                                                   : "end_turn");
    const JsonValue *usage = json_get(v, "usage");
    if (usage && usage->type == JSON_OBJECT) {
        s->input_tokens = (u64)MAX(json_int(json_get(usage, "prompt_tokens"), 0), 0);
        s->output_tokens = (u64)MAX(json_int(json_get(usage, "completion_tokens"), 0), 0);
        s->cache_read =
            (u64)MAX(json_int(json_path(usage, "prompt_tokens_details.cached_tokens"), 0), 0);
    }
}

// Turns what was gathered into the message.
static void finish(ModelStream *s) {
    u32 calls = 0;
    for (usize i = 0; i < s->partials.len; i++) {
        AiPartial *p = &s->partials.items[i];
        Str text = buf_str(&p->text);
        if (p->kind == AI_TEXT) {
            if (text.len || p->extra.len) {
                ai_add_block(&s->message, AI_TEXT, text, S(""), S(""), false);
                ai_block_set_signature(&array_last(&s->message.blocks), buf_str(&p->extra));
            }
        } else if (p->kind == AI_TOOL_USE) {
            char made[32];
            snprintf(made, sizeof made, "call_%zu", i);
            if (!p->name) continue; // a slot nothing was put in
            ai_add_block(&s->message, AI_TOOL_USE, text.len ? text : S("{}"),
                         p->id && *p->id ? str_from_cstr(p->id) : str_from_cstr(made),
                         str_from_cstr(p->name), false);
            ai_block_set_signature(&array_last(&s->message.blocks), buf_str(&p->extra));
            calls++;
        } else if (p->thinking) {
            ByteBuf raw = {0};
            JsonWriter w = json_writer(&raw);
            json_begin_object(&w);
            json_key(&w, "type");
            json_write_str(&w, S("thinking"));
            json_key(&w, "thinking");
            json_write_str(&w, text);
            json_key(&w, "signature");
            json_write_str(&w, buf_str(&p->extra));
            json_end_object(&w);
            ai_add_block(&s->message, AI_OPAQUE, buf_str(&raw), S(""), S("thinking"), false);
            array_free(&raw);
        } else if (p->name) {
            ai_add_block(&s->message, AI_OPAQUE, text, S(""), str_from_cstr(p->name), false);
        }
    }
    // Where another model took over, what the first one thought and asked for
    // is not to be sent back; its text and the mark of the switch are.
    i64 boundary = -1;
    for (usize i = 0; i < s->message.blocks.len; i++) {
        const AiBlock *b = &s->message.blocks.items[i];
        if (b->kind == AI_OPAQUE && !strcmp(b->name, "fallback")) boundary = (i64)i;
    }
    for (i64 i = boundary - 1; i >= 0; i--) {
        AiBlock *b = &s->message.blocks.items[i];
        if (b->kind == AI_TEXT || (b->kind == AI_OPAQUE && !strcmp(b->name, "fallback"))) continue;
        calls -= b->kind == AI_TOOL_USE;
        block_free(b);
        array_remove(&s->message.blocks, (usize)i);
    }
    // Some local servers say "stop" after asking for a tool.
    if (s->provider != AI_ANTHROPIC && calls && strcmp(s->stop_reason, "max_tokens") != 0)
        snprintf(s->stop_reason, sizeof s->stop_reason, "tool_use");
    if (!s->stop_reason[0]) snprintf(s->stop_reason, sizeof s->stop_reason, "end_turn");
}

void model_stream_event(ModelStream *s, Str event, Str data) {
    UNUSED(event); // every event names its kind in its data as well
    if (s->done) return;
    if (s->provider == AI_OPENAI && str_eq(str_trim(data), S("[DONE]"))) {
        s->done = true;
    } else {
        ArenaMark scratch = scratch_begin(NULL);
        const JsonValue *v = json_parse(scratch.arena, data, NULL);
        if (!v || v->type != JSON_OBJECT)
            stream_error(s, S("malformed answer: an event that is not JSON"));
        else if (s->provider == AI_ANTHROPIC)
            anthropic_event(s, v);
        else if (s->provider == AI_GEMINI)
            gemini_event(s, v);
        else
            openai_event(s, v);
        scratch_end(scratch);
    }
    if (s->done && !s->error[0]) finish(s);
}

void model_stream_end(ModelStream *s) {
    if (s->done || s->provider != AI_GEMINI) return;
    if (!s->stop_reason[0]) {
        snprintf(s->error, sizeof s->error, "the answer stopped before its end");
        s->done = true;
        return;
    }
    s->done = true;
    finish(s);
}

// --- a request under way ---------------------------------------------------------------------

struct ModelCall {
    HttpCall *http;
    SseParser sse;
    ModelStream stream;
    ByteBuf refused; // the body of an answer that is not a stream
    char *secret;    // never to appear in a message
    char error[600];
    bool over;
    u32 retry_after;
};

ModelCall *model_call_start(const AiRequest *r, void (*wake)(void *user), void *user) {
    ModelCall *c = calloc(1, sizeof *c);
    ASSERT(c);
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf body = {0};
    ai_build_body(r, &body);
    HttpHeader headers[8];
    HttpRequest req = {.method = "POST",
                       .url = ai_request_url(r->config, r->model, scratch.arena),
                       .headers = headers,
                       .body = buf_str(&body)};
    req.header_count = ai_request_headers(r->config, r->model, r->completion, scratch.arena,
                                          headers, ARRAY_LEN(headers));
    c->http = http_start(&req, wake, user);
    sse_init(&c->sse, 0);
    model_stream_init(&c->stream, r->config->provider);
    if (r->config->api_key) c->secret = strdup(r->config->api_key);
    array_free(&body);
    scratch_end(scratch);
    return c;
}

static void on_event(void *user, Str event, Str data) {
    ModelCall *c = user;
    model_stream_event(&c->stream, event, data);
}

static void on_body(void *user, Str bytes) {
    ModelCall *c = user;
    if (http_status(c->http) == 200) {
        sse_feed(&c->sse, bytes, on_event, c);
    } else if (c->refused.len < AI_MAX_ERROR_BODY) {
        array_append(&c->refused, (const u8 *)bytes.ptr,
                     MIN(bytes.len, AI_MAX_ERROR_BODY - c->refused.len));
    }
}

static void set_error(ModelCall *c, const char *fmt, ...) WYE_PRINTF(2, 3);
static void set_error(ModelCall *c, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->error, sizeof c->error, fmt, ap);
    va_end(ap);
    // Whatever the other side echoes, the key is not repeated.
    usize n = c->secret ? strlen(c->secret) : 0;
    for (char *at = n >= 4 ? strstr(c->error, c->secret) : NULL; at; at = strstr(at, c->secret))
        memset(at, '*', n);
    for (char *p = c->error; *p; p++)
        if ((u8)*p < ' ') *p = ' ';
    if (!c->error[0]) snprintf(c->error, sizeof c->error, "the request failed");
}

bool model_call_poll(ModelCall *c) {
    if (c->over) return false;
    bool running = http_poll(c->http, on_body, c);
    int status = http_status(c->http);
    // A stream that ends with nothing to say of its end has ended well, for Gemini.
    if (!running && status == 200 && !http_error(c->http) && !c->sse.failed)
        model_stream_end(&c->stream);
    if (c->stream.done) {
        // The answer is whole; whatever else is on the wire does not matter.
        if (c->stream.error[0]) set_error(c, "%s", c->stream.error);
        c->over = true;
    } else if (c->sse.failed) {
        set_error(c, "the answer holds an event that is too large");
        c->over = true;
    } else if (!running) {
        c->over = true;
        Str after;
        if (http_header(c->http, "retry-after", &after)) {
            for (usize i = 0; i < after.len && after.ptr[i] >= '0' && after.ptr[i] <= '9'; i++)
                c->retry_after = MIN(c->retry_after * 10 + (u32)(after.ptr[i] - '0'), 3600u);
        }
        if (http_error(c->http)) {
            set_error(c, "%s", http_error(c->http));
        } else if (status != 200) {
            ArenaMark scratch = scratch_begin(NULL);
            const JsonValue *v = json_parse(scratch.arena, buf_str(&c->refused), NULL);
            Str why =
                json_str(json_path(v, "error.message"), json_str(json_get(v, "error"), S("")));
            set_error(c, "the service answered %d%s%.*s", status, why.len ? ": " : "",
                      (int)MIN(why.len, 400), why.ptr);
            scratch_end(scratch);
        } else {
            set_error(c, "the answer stopped before its end");
        }
    }
    return !c->over;
}

ModelStream *model_call_stream(ModelCall *c) {
    return &c->stream;
}

const char *model_call_error(const ModelCall *c) {
    return c->error[0] ? c->error : NULL;
}

int model_call_status(const ModelCall *c) {
    return http_status(c->http);
}

u32 model_call_retry_after(const ModelCall *c) {
    return c->retry_after;
}

void model_call_free(ModelCall *c) {
    if (!c) return;
    http_free(c->http);
    sse_free(&c->sse);
    model_stream_free(&c->stream);
    array_free(&c->refused);
    if (c->secret) memset(c->secret, 0, strlen(c->secret));
    free(c->secret);
    free(c);
}
