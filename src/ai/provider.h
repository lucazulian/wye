// ai/provider: talking to a model. Anthropic's Messages API, Google's Gemini API (ai/gemini.h)
// and the chat completions format of OpenAI and of local servers (Ollama, llama.cpp...), all as
// streams of server-sent events. Headless.
//
// A conversation is kept in a neutral shape and written out in the provider's
// own for every request. What a model returns that Wye has no use for but the
// provider wants back unchanged (thinking blocks) is kept as it came.
#ifndef WYE_AI_PROVIDER_H
#define WYE_AI_PROVIDER_H

#include "net/http.h"
#include "base/json.h"
#include "workspace/settings_schema.h"

#define AI_MAX_BLOCKS 512        // content blocks in one answer
#define AI_MAX_ERROR_BODY KB(64) // of an answer that is an error

typedef enum AiProvider { AI_ANTHROPIC, AI_OPENAI, AI_GEMINI } AiProvider;

// How the tools of MCP servers are offered to the agent's model (ai/agent.h).
typedef enum AiMcpLoading {
    AI_MCP_LOAD_AUTO,      // whole while they are few, on demand when they are many
    AI_MCP_LOAD_ALL,       // whole, always
    AI_MCP_LOAD_ON_DEMAND, // on demand, always
} AiMcpLoading;

// Where the views of MCP Apps show.
typedef enum AiMcpApps {
    AI_MCP_APPS_LINK, // a link in the thread, opened in the browser when followed
    AI_MCP_APPS_OPEN, // opened in the browser at once
    AI_MCP_APPS_OFF,  // none: the servers are not told Wye shows them
} AiMcpApps;

// Who makes pictures for the generate_image tool (ai/image_gen.h).
typedef enum AiImageProvider { AI_IMAGE_NONE, AI_IMAGE_GEMINI, AI_IMAGE_OPENAI } AiImageProvider;

// The levels of effort a model can be asked to think with, from the least; "" is the model's
// own default. Each provider is sent its own form (Anthropic's effort, OpenAI's
// reasoning_effort, Gemini's thinking level or budget).
#define AI_EFFORT_LEVELS "low", "medium", "high", "xhigh", "max"
// Whether `effort` is "" or one of the levels.
bool ai_effort_valid(Str effort);

typedef struct AiConfig {
    AiProvider provider;
    char model[128];
    char completion_model[128];
    char base_url[512];
    char api_key_env[64]; // the variable the key is read from
    char effort[16];      // "", or low, medium, high, xhigh, max
    char *api_key;        // from the environment only; never written anywhere
    bool refusal_fallback;
    u32 max_tokens;
    // Compaction (ai/agent.h): the tokens the model can read, 0 for its provider's usual, and
    // the share of them, in percent, past which a thread is compacted by itself; 0: never.
    u32 context_window;
    u8 compact_at;
    bool notify;         // a notification when a thread finishes or asks, the window not active
    u8 notify_sound;     // AiNotifySound
    u8 mcp_tool_loading; // AiMcpLoading
    u8 mcp_apps;         // AiMcpApps
    // Pictures.
    u8 image_provider; // AiImageProvider
    char image_model[128];
    char image_base_url[512];
    char image_api_key_env[64];
    char image_aspect_ratio[8]; // "1:1", "16:9"...
    char *image_api_key;        // from the environment only
} AiConfig;

// When a thread that finishes or asks is heard.
typedef enum AiNotifySound {
    AI_SOUND_NEVER,
    AI_SOUND_WHEN_HIDDEN, // while the window is not the active one
    AI_SOUND_ALWAYS,
} AiNotifySound;

// Anthropic, its most capable model for the agent and its fastest for
// completions, the key in ANTHROPIC_API_KEY.
// c is zeroed or was loaded before: a key it holds is kept.
void ai_config_default(AiConfig *c);
// Applies the "ai" object of the settings (may be NULL), then reads the key
// from the environment. A key written in the settings is ignored.
void ai_config_load(AiConfig *c, const JsonValue *ai);
// Writes the members of "ai" that the configuration holds, in the form ai_config_load reads.
// Never the key: it has no place in a file.
void ai_config_write(JsonWriter *w, const AiConfig *c);
// The rows of the members ai_config_write writes, as keys under "ai" (workspace/settings_schema).
const SettingRow *ai_settings_schema(u32 *count);
void ai_config_free(AiConfig *c);
// Whether requests can be made: a hosted provider needs a key.
bool ai_config_usable(const AiConfig *c);
// The tokens a model of this configuration can read: what the settings say, else the provider's
// usual (200,000 for Anthropic, 1,000,000 for Gemini). 0 when nobody knows, as for a local server.
u64 ai_context_window(const AiConfig *c);

typedef enum AiBlockKind {
    AI_TEXT,
    AI_TOOL_USE,    // id, name; text is the input, a JSON object
    AI_TOOL_RESULT, // id; text is the result
    AI_OPAQUE,      // text is the provider's own JSON; name its type
} AiBlockKind;

typedef struct AiBlock {
    AiBlockKind kind;
    char *text, *id, *name;
    bool is_error;
    char *signature; // what the provider asks to have back with the block (Gemini's thought
                     // signature), or NULL
} AiBlock;

typedef struct AiMessage {
    bool assistant;
    Array(AiBlock) blocks;
} AiMessage;

// The messages are kept whole. Once a thread was compacted (ai/agent.h), `summary` stands for
// the first `summarised` of them in what the model is sent: see ai_conversation_view.
typedef struct AiConversation {
    Array(AiMessage) messages;
    u64 context;      // tokens last reported, so the next request can compact even after a restart
    char *summary;    // NULL: none
    usize summarised; // 0 without a summary; never the place of a message of tool results
} AiConversation;

AiMessage *ai_add_message(AiConversation *c, bool assistant);
void ai_add_block(AiMessage *m, AiBlockKind kind, Str text, Str id, Str name, bool is_error);
// Sets the signature of a block (empty: none).
void ai_block_set_signature(AiBlock *b, Str signature);
void ai_message_free(AiMessage *m);
void ai_conversation_free(AiConversation *c);
// The summary now stands for the first `summarised` messages (empty: none does).
void ai_conversation_set_summary(AiConversation *c, Str summary, usize summarised);
// What a request sends of the first `upto` messages: the summary in place of those it stands
// for, as the person's words, then the others. `ask`, when not empty, is added as what the
// person says last. The summary and `ask` join the person's message beside them when there is
// one, so that the two sides still take turns. The view is in the arena and shares its blocks
// with `c`: it is not freed, and is good until `c` changes.
AiConversation ai_conversation_view(const AiConversation *c, Arena *arena, usize upto, Str ask);
// How the summary begins in what the model is sent.
#define AI_SUMMARY_LEAD "[The conversation up to here was too long to keep whole."

typedef struct AiTool {
    Str name, description;
    Str schema; // a JSON Schema object
} AiTool;

typedef struct AiRequest {
    const AiConfig *config;
    const char *model;
    Str system;
    const AiConversation *conversation; // every message of it is sent: its summary is not read
    const AiTool *tools;
    u32 tool_count;
    u32 max_tokens;
    bool completion; // a short answer wanted quickly: no thinking, no fallbacks
} AiRequest;

// The body of the request, and where it goes with which headers (in arena).
void ai_build_body(const AiRequest *r, ByteBuf *out);
Str ai_request_url(const AiConfig *c, const char *model, Arena *arena);
u32 ai_request_headers(const AiConfig *c, const char *model, bool completion, Arena *arena,
                       HttpHeader *out, u32 max);

// --- the answer, as it streams in ---------------------------------------------------

typedef struct AiPartial {
    AiBlockKind kind;
    bool open, used, thinking;
    ByteBuf text, extra; // extra: a thinking block's signature, or the signature of a Gemini part
    char *id, *name;
} AiPartial;

// How fast an answer streams, in output tokens a second. Pauses longer than
// a moment (a tool at work, a slow network) are left out of the time.
typedef struct RateMeter {
    u64 first_ns, last_ns, active_ns;
    u64 chars; // of what streamed, to guess the tokens when nobody counts them
} RateMeter;

// Something of the answer arrived at now_ns.
void rate_text(RateMeter *m, Str text, u64 now_ns);
// tokens: the answer's output tokens as counted by the provider, 0 when not
// known; the rate is then guessed from the length (*estimated). 0: too soon to say.
f64 rate_value(const RateMeter *m, u64 tokens, bool *estimated);

typedef struct ModelStream {
    AiProvider provider;
    AiMessage message; // complete once done
    Array(AiPartial) partials;
    char stop_reason[32]; // end_turn, tool_use, max_tokens, refusal...
    char error[512];
    bool done;
    u64 input_tokens, output_tokens;
    u64 cache_read, cache_write; // input tokens read from the cache, and written to it
    RateMeter meter;
    // Called as the answer grows; either may be NULL.
    void (*on_text)(void *user, Str delta);
    void (*on_tool)(void *user, Str name);
    void *user;
} ModelStream;

void model_stream_init(ModelStream *s, AiProvider provider);
void model_stream_free(ModelStream *s);
// One server-sent event.
void model_stream_event(ModelStream *s, Str event, Str data);
// The stream ended without an error. Gemini's ends with no event of its own: the answer is
// complete if it said why it finished. A no-op for the others, whose last event says so.
void model_stream_end(ModelStream *s);

// A request under way: HTTP, events and the answer together.
typedef struct ModelCall ModelCall;
ModelCall *model_call_start(const AiRequest *r, void (*wake)(void *user), void *user);
// Main thread. False once it is over.
bool model_call_poll(ModelCall *c);
ModelStream *model_call_stream(ModelCall *c);
// NULL when the answer arrived whole.
const char *model_call_error(const ModelCall *c);
// The HTTP status of a refused request, and how long it asks to wait (seconds, 0: unsaid).
int model_call_status(const ModelCall *c);
u32 model_call_retry_after(const ModelCall *c);
void model_call_free(ModelCall *c);

#endif
