// Tests of the Gemini provider (ai/gemini.c), the levels of reasoning each provider is sent, and
// the pictures of the generate_image tool (ai/image_gen.c). The services are played by a server
// on the loopback interface in the test itself (net/http_serve.h). Nothing here reaches a
// network.
#include "test.h"

#include "ai/gemini.h"
#include "ai/image_gen.h"
#include "ai/provider.h"
#include "net/http_serve.h"
#include "platform/os.h"

#include <stdlib.h>

static Str buf_text(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static AiConfig gemini_config(void) {
    AiConfig c = {0};
    ArenaMark scratch = scratch_begin(NULL);
    ai_config_load(&c, json_parse(scratch.arena, S("{\"provider\":\"gemini\"}"), NULL));
    scratch_end(scratch);
    return c;
}

static const JsonValue *body_json(const AiRequest *r, Arena *arena) {
    ByteBuf out = {0};
    ai_build_body(r, &out);
    const JsonValue *v = json_parse(arena, buf_text(&out), NULL);
    array_free(&out);
    return v;
}

TEST(gemini_config_defaults) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    ai_config_load(&c, json_parse(scratch.arena, S("{\"provider\":\"gemini\"}"), NULL));
    CHECK_EQ(c.provider, AI_GEMINI);
    CHECK_STR(str_from_cstr(c.base_url), S(GEMINI_BASE_URL));
    CHECK_STR(str_from_cstr(c.api_key_env), S("GEMINI_API_KEY"));
    CHECK_STR(str_from_cstr(c.model), S("gemini-3.8-flash"));
    CHECK_STR(str_from_cstr(c.completion_model), S("gemini-3.5-flash-lite"));
    ai_config_free(&c);
    // What the person says wins.
    ai_config_load(&c, json_parse(scratch.arena,
                                  S("{\"provider\":\"gemini\",\"model\":\"gemini-3.1-pro-preview\","
                                    "\"base_url\":\"http://127.0.0.1:9/\",\"effort\":\"high\"}"),
                                  NULL));
    CHECK_STR(str_from_cstr(c.model), S("gemini-3.1-pro-preview"));
    CHECK_STR(str_from_cstr(c.base_url), S("http://127.0.0.1:9"));
    CHECK_STR(str_from_cstr(c.effort), S("high"));
    ai_config_free(&c);
    scratch_end(scratch);
}

TEST(gemini_url_and_headers) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = gemini_config();
    CHECK_STR(ai_request_url(&c, "gemini-3.8-flash", scratch.arena),
              S(GEMINI_BASE_URL "/v1beta/models/gemini-3.8-flash:streamGenerateContent?alt=sse"));
    CHECK_STR(gemini_url(&c, "models/gemini-3.8-flash", scratch.arena),
              S(GEMINI_BASE_URL "/v1beta/models/gemini-3.8-flash:streamGenerateContent?alt=sse"));
    // A name that could change the address is refused.
    CHECK_STR(gemini_url(&c, "../x", scratch.arena), S(""));
    CHECK_STR(gemini_url(&c, "a?b", scratch.arena), S(""));
    CHECK_STR(gemini_url(&c, "", scratch.arena), S(""));
    free(c.api_key);
    c.api_key = strdup("placeholder-key");
    HttpHeader h[8];
    u32 n = ai_request_headers(&c, c.model, false, scratch.arena, h, 8);
    bool key = false, bearer = false;
    for (u32 i = 0; i < n; i++) {
        key |= str_eq(h[i].name, S("x-goog-api-key")) && str_eq(h[i].value, S("placeholder-key"));
        bearer |= str_eq(h[i].name, S("Authorization"));
    }
    CHECK(key && !bearer);
    ai_config_free(&c);
    scratch_end(scratch);
}

TEST(gemini_thinking_levels_and_budgets) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // Gemini 3 and later: a level; "max" is their highest.
    CHECK_STR(gemini_thinking(a, "gemini-3.8-flash", "", false), S(""));
    CHECK_STR(gemini_thinking(a, "gemini-3.8-flash", "low", false),
              S("{\"thinkingLevel\":\"low\"}"));
    CHECK_STR(gemini_thinking(a, "gemini-3.8-flash", "xhigh", false),
              S("{\"thinkingLevel\":\"xhigh\"}"));
    CHECK_STR(gemini_thinking(a, "models/gemini-3.1-pro-preview", "max", false),
              S("{\"thinkingLevel\":\"xhigh\"}"));
    CHECK_STR(gemini_thinking(a, "gemini-3.8-flash", "bogus", false), S(""));
    // Gemini 2: a budget of tokens, smaller on Flash.
    CHECK_STR(gemini_thinking(a, "gemini-2.5-flash", "low", false), S("{\"thinkingBudget\":1024}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-pro", "max", false), S("{\"thinkingBudget\":32768}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-pro", "medium", false),
              S("{\"thinkingBudget\":8192}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-pro", "high", false), S("{\"thinkingBudget\":16384}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-flash", "max", false),
              S("{\"thinkingBudget\":24576}"));
    // A completion thinks as little as the model allows.
    CHECK_STR(gemini_thinking(a, "gemini-3.5-flash-lite", "high", true),
              S("{\"thinkingLevel\":\"minimal\"}"));
    CHECK_STR(gemini_thinking(a, "gemini-3.1-pro-preview", "", true),
              S("{\"thinkingLevel\":\"low\"}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-flash", "", true), S("{\"thinkingBudget\":0}"));
    CHECK_STR(gemini_thinking(a, "gemini-2.5-pro", "", true), S("{\"thinkingBudget\":128}"));
    scratch_end(scratch);
}

TEST(ai_effort_levels) {
    CHECK(ai_effort_valid(S("")));
    CHECK(ai_effort_valid(S("low")));
    CHECK(ai_effort_valid(S("max")));
    CHECK(!ai_effort_valid(S("LOW")));
    CHECK(!ai_effort_valid(S("extreme")));
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    // A level that is not one is the model's default.
    ai_config_load(&c, json_parse(scratch.arena, S("{\"effort\":\"extreme\"}"), NULL));
    CHECK_STR(str_from_cstr(c.effort), S(""));
    ai_config_free(&c);
    scratch_end(scratch);
}

TEST(ai_reasoning_effort_reaches_each_provider) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConversation conv = {0};
    ai_add_block(ai_add_message(&conv, false), AI_TEXT, S("hi"), S(""), S(""), false);
    // OpenAI's format: reasoning_effort, not for a completion.
    AiConfig c = {0};
    ai_config_load(
        &c, json_parse(scratch.arena,
                       S("{\"provider\":\"openai\",\"model\":\"m\",\"effort\":\"xhigh\"}"), NULL));
    AiRequest r = {.config = &c, .model = c.model, .conversation = &conv, .max_tokens = 100};
    const JsonValue *v = body_json(&r, scratch.arena);
    CHECK_STR(json_str(json_get(v, "reasoning_effort"), S("")), S("xhigh"));
    r.completion = true;
    v = body_json(&r, scratch.arena);
    CHECK(json_get(v, "reasoning_effort") == NULL);
    ai_config_free(&c);
    // Without a level, nothing is sent.
    ai_config_load(&c,
                   json_parse(scratch.arena, S("{\"provider\":\"openai\",\"model\":\"m\"}"), NULL));
    r = (AiRequest){.config = &c, .model = c.model, .conversation = &conv, .max_tokens = 100};
    CHECK(json_get(body_json(&r, scratch.arena), "reasoning_effort") == NULL);
    ai_config_free(&c);
    // Gemini: generationConfig.thinkingConfig.
    ai_config_load(
        &c, json_parse(scratch.arena, S("{\"provider\":\"gemini\",\"effort\":\"medium\"}"), NULL));
    r = (AiRequest){.config = &c, .model = c.model, .conversation = &conv, .max_tokens = 100};
    v = body_json(&r, scratch.arena);
    CHECK_STR(json_str(json_path(v, "generationConfig.thinkingConfig.thinkingLevel"), S("")),
              S("medium"));
    CHECK_EQ(json_int(json_path(v, "generationConfig.maxOutputTokens"), 0), 100);
    ai_config_free(&c);
    ai_conversation_free(&conv);
    scratch_end(scratch);
}

TEST(gemini_body_writes_the_conversation) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = gemini_config();
    AiConversation conv = {0};
    AiMessage *m = ai_add_message(&conv, false);
    ai_add_block(
        m, AI_OPAQUE,
        S("{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/png\","
          "\"data\":\"iVBORw0KGgo=\"}}"),
        S(""), S("image"), false);
    ai_add_block(m, AI_TEXT, S("what is it?"), S(""), S(""), false);
    m = ai_add_message(&conv, true);
    ai_add_block(m, AI_TEXT, S("Let me look."), S(""), S(""), false);
    ai_add_block(m, AI_TOOL_USE, S("{\"path\":\"a.c\"}"), S("call-1"), S("read_file"), false);
    ai_block_set_signature(&array_last(&m->blocks), S("sig-1"));
    ai_add_block(m, AI_TOOL_USE, S("{}"), S("gemini_call_3"), S("list_files"), false);
    ai_add_block(m, AI_OPAQUE, S("{\"executableCode\":{\"code\":\"1\"}}"), S(""), S("gemini_part"),
                 false);
    // Anthropic's thinking has no place here.
    ai_add_block(m, AI_OPAQUE, S("{\"type\":\"thinking\"}"), S(""), S("thinking"), false);
    m = ai_add_message(&conv, false);
    ai_add_block(m, AI_TOOL_RESULT, S("int x;"), S("call-1"), S(""), false);
    ai_add_block(m, AI_TOOL_RESULT, S("no such folder"), S("gemini_call_3"), S(""), true);
    // A result for a call no longer in the conversation; a file kept without its data.
    ai_add_block(m, AI_TOOL_RESULT, S("late"), S("call-gone"), S(""), false);
    ai_add_block(m, AI_OPAQUE,
                 S("{\"type\":\"document\",\"source\":{\"type\":\"base64\","
                   "\"media_type\":\"application/pdf\",\"data\":\"\"}}"),
                 S(""), S("document"), false);
    // A turn with nothing to send is left out.
    m = ai_add_message(&conv, true);
    ai_add_block(m, AI_TEXT, S(""), S(""), S(""), false);
    AiTool tool = {S("read_file"), S("Reads."), S("{\"type\":\"object\"}")};
    AiRequest r = {.config = &c,
                   .model = c.model,
                   .system = S("Be brief."),
                   .conversation = &conv,
                   .tools = &tool,
                   .tool_count = 1,
                   .max_tokens = 64};
    const JsonValue *v = body_json(&r, scratch.arena);
    CHECK(v != NULL);
    CHECK_STR(json_str(json_path(v, "systemInstruction.parts")->items[0]->members[0].value, S("")),
              S("Be brief."));
    const JsonValue *decl = json_get(json_at(json_get(v, "tools"), 0), "functionDeclarations");
    CHECK_STR(json_str(json_get(json_at(decl, 0), "name"), S("")), S("read_file"));
    CHECK(json_get(json_at(decl, 0), "parametersJsonSchema") != NULL);
    const JsonValue *contents = json_get(v, "contents");
    CHECK_EQ(contents->item_count, 3);
    const JsonValue *user = json_at(contents, 0);
    CHECK_STR(json_str(json_get(user, "role"), S("")), S("user"));
    CHECK_EQ(json_get(user, "parts")->item_count, 2); // the picture, then the text
    CHECK_STR(
        json_str(json_path(json_at(json_get(user, "parts"), 0), "inlineData.mimeType"), S("")),
        S("image/png"));
    const JsonValue *model = json_get(json_at(contents, 1), "parts");
    CHECK_STR(json_str(json_get(json_at(contents, 1), "role"), S("")), S("model"));
    CHECK_EQ(model->item_count, 4);
    const JsonValue *call = json_at(model, 1);
    CHECK_STR(json_str(json_path(call, "functionCall.name"), S("")), S("read_file"));
    CHECK_STR(json_str(json_path(call, "functionCall.id"), S("")), S("call-1"));
    CHECK_STR(json_str(json_path(call, "functionCall.args.path"), S("")), S("a.c"));
    CHECK_STR(json_str(json_get(call, "thoughtSignature"), S("")), S("sig-1"));
    // An id Wye made up is not sent.
    CHECK(json_path(json_at(model, 2), "functionCall.id") == NULL);
    CHECK(json_get(json_at(model, 3), "executableCode") != NULL);
    const JsonValue *results = json_get(json_at(contents, 2), "parts");
    CHECK_STR(json_str(json_path(json_at(results, 0), "functionResponse.name"), S("")),
              S("read_file"));
    CHECK_STR(json_str(json_path(json_at(results, 0), "functionResponse.response.result"), S("")),
              S("int x;"));
    CHECK_STR(json_str(json_path(json_at(results, 1), "functionResponse.name"), S("")),
              S("list_files"));
    CHECK_STR(json_str(json_path(json_at(results, 1), "functionResponse.response.error"), S("")),
              S("no such folder"));
    // The id goes back with the result when the model gave it, not when Wye made it up.
    CHECK_STR(json_str(json_path(json_at(results, 0), "functionResponse.id"), S("")), S("call-1"));
    CHECK(json_path(json_at(results, 1), "functionResponse.id") == NULL);
    CHECK_STR(json_str(json_path(json_at(results, 2), "functionResponse.name"), S("")),
              S("unknown"));
    CHECK(json_get(json_at(results, 3), "inlineData") == NULL);
    CHECK_STR(json_str(json_get(json_at(results, 3), "text"), S("")),
              S("[a file that could not be sent]"));
    ai_conversation_free(&conv);
    ai_config_free(&c);
    scratch_end(scratch);
}

static void feed(ModelStream *s, const char *json) {
    model_stream_event(s, S(""), str_from_cstr(json));
}

TEST(gemini_stream_text_calls_and_usage) {
    ModelStream s;
    model_stream_init(&s, AI_GEMINI);
    feed(&s,
         "{\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"Hel\"}]}}]}");
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"lo\"},{\"thought\":true,"
             "\"text\":\"pondering\"}]}}]}");
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"name\":\"read_file\","
             "\"args\":{\"path\":\"x\"},\"id\":\"c9\"},\"thoughtSignature\":\"S1\"},"
             "{\"functionCall\":{\"name\":\"list_files\"}}]},\"finishReason\":\"STOP\"}],"
             "\"usageMetadata\":{\"promptTokenCount\":100,\"cachedContentTokenCount\":40,"
             "\"candidatesTokenCount\":7,\"thoughtsTokenCount\":3}}");
    CHECK(!s.done); // Gemini's stream ends without an event of its own
    model_stream_end(&s);
    CHECK(s.done);
    CHECK_STR(str_from_cstr(s.error), S(""));
    // Asking for tools, whatever it said of why it stopped.
    CHECK_STR(str_from_cstr(s.stop_reason), S("tool_use"));
    CHECK_EQ(s.input_tokens, 60);
    CHECK_EQ(s.cache_read, 40);
    CHECK_EQ(s.output_tokens, 10);
    CHECK_EQ(s.message.blocks.len, 4);
    const AiBlock *b = s.message.blocks.items;
    CHECK(b[0].kind == AI_TEXT && !strcmp(b[0].text, "Hello"));
    CHECK(b[1].kind == AI_OPAQUE && !strcmp(b[1].name, "gemini_part"));
    CHECK(b[2].kind == AI_TOOL_USE && !strcmp(b[2].id, "c9") && !strcmp(b[2].name, "read_file"));
    CHECK(b[2].signature && !strcmp(b[2].signature, "S1"));
    CHECK(b[3].kind == AI_TOOL_USE && !strncmp(b[3].id, "gemini_call_", 12));
    CHECK(b[3].text && !strcmp(b[3].text, "{}"));
    model_stream_free(&s);
}

// Parts of no kind Wye knows are kept as they came, to be sent back; counts that are missing
// are none.
TEST(gemini_stream_odd_parts_and_counts) {
    ModelStream s;
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"a\"},{\"videoMetadata\":{}},"
             "{\"text\":7},{\"text\":\"b\"}]},\"finishReason\":\"STOP\"}],\"usageMetadata\":{"
             "\"candidatesTokenCount\":2}}");
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.error), S(""));
    CHECK_EQ(s.message.blocks.len, 4);
    if (s.message.blocks.len == 4) {
        const AiBlock *b = s.message.blocks.items;
        CHECK(b[0].kind == AI_TEXT && !strcmp(b[0].text, "a"));
        CHECK(b[1].kind == AI_OPAQUE && !strcmp(b[1].text, "{\"videoMetadata\":{}}"));
        CHECK(b[2].kind == AI_OPAQUE && !strcmp(b[2].text, "{\"text\":7}"));
        CHECK(b[3].kind == AI_TEXT && !strcmp(b[3].text, "b"));
    }
    CHECK_EQ(s.input_tokens, 0);
    CHECK_EQ(s.output_tokens, 2);
    model_stream_free(&s);
    // Of the counts, only the prompt's: nothing cached, nothing written.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"x\"}]},\"finishReason\":"
             "\"STOP\"}],\"usageMetadata\":{\"promptTokenCount\":5,\"thoughtsTokenCount\":0}}");
    model_stream_end(&s);
    CHECK_EQ(s.input_tokens, 5);
    CHECK_EQ(s.cache_read, 0);
    CHECK_EQ(s.output_tokens, 0);
    model_stream_free(&s);
    // A function's name of 128 characters is still one.
    model_stream_init(&s, AI_GEMINI);
    char name[129];
    memset(name, 'f', 128);
    name[128] = 0;
    char named[400];
    snprintf(named, sizeof named,
             "{\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"name\":\"%s\"}}]},"
             "\"finishReason\":\"STOP\"}]}",
             name);
    feed(&s, named);
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.error), S(""));
    CHECK(s.message.blocks.len == 1 && !strcmp(s.message.blocks.items[0].name, name));
    model_stream_free(&s);
    // An answer of more parts than any answer has is refused.
    model_stream_init(&s, AI_GEMINI);
    ByteBuf many = {0};
    const char *start = "{\"candidates\":[{\"content\":{\"parts\":[";
    array_append(&many, (const u8 *)start, strlen(start));
    for (u32 i = 0; i <= AI_MAX_BLOCKS; i++) {
        const char *call = "{\"functionCall\":{\"name\":\"f\"}},";
        array_append(&many, (const u8 *)call, strlen(call));
    }
    many.len--;
    array_append(&many, (const u8 *)"]}}]}", 5);
    model_stream_event(&s, S(""), buf_text(&many));
    CHECK(strstr(s.error, "too many parts") != NULL);
    array_free(&many);
    model_stream_free(&s);
}

TEST(gemini_stream_endings) {
    ModelStream s;
    // Cut off: no reason given.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"half\"}]}}]}");
    model_stream_end(&s);
    CHECK(s.error[0] != 0);
    model_stream_free(&s);
    // The longest answer.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"long\"}]},"
             "\"finishReason\":\"MAX_TOKENS\"}]}");
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.stop_reason), S("max_tokens"));
    model_stream_free(&s);
    // Refused, for the answer or for the question.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"finishReason\":\"SAFETY\"}]}");
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.stop_reason), S("refusal"));
    model_stream_free(&s);
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"promptFeedback\":{\"blockReason\":\"PROHIBITED_CONTENT\"}}");
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.stop_reason), S("refusal"));
    model_stream_free(&s);
    // A call it could not write.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"finishReason\":\"MALFORMED_FUNCTION_CALL\"}]}");
    CHECK(s.done && strstr(s.error, "MALFORMED_FUNCTION_CALL") != NULL);
    model_stream_free(&s);
    // An error in the stream.
    model_stream_init(&s, AI_GEMINI);
    feed(&s,
         "{\"error\":{\"code\":429,\"status\":\"RESOURCE_EXHAUSTED\",\"message\":\"slow down\"}}");
    CHECK(s.done && strstr(s.error, "slow down") != NULL);
    model_stream_free(&s);
    // A function call without a name.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"args\":{}}}]}}]}");
    CHECK(s.done && s.error[0]);
    model_stream_free(&s);
    // A signature alone closes the text before it.
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"done\"},{\"text\":\"\","
             "\"thoughtSignature\":\"S2\"}]},\"finishReason\":\"STOP\"}]}");
    model_stream_end(&s);
    CHECK_STR(str_from_cstr(s.stop_reason), S("end_turn"));
    CHECK_EQ(s.message.blocks.len, 1);
    CHECK(s.message.blocks.items[0].signature &&
          !strcmp(s.message.blocks.items[0].signature, "S2"));
    model_stream_free(&s);
}

// The signature of a part goes back with it: a stream read, then written as the next request.
TEST(gemini_signatures_round_trip) {
    ArenaMark scratch = scratch_begin(NULL);
    ModelStream s;
    model_stream_init(&s, AI_GEMINI);
    feed(&s, "{\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"name\":\"t\","
             "\"args\":{\"a\":1}},\"thoughtSignature\":\"SIG\"}]},\"finishReason\":\"STOP\"}]}");
    model_stream_end(&s);
    AiConversation conv = {0};
    ai_add_block(ai_add_message(&conv, false), AI_TEXT, S("go"), S(""), S(""), false);
    array_push(&conv.messages, s.message);
    s.message = (AiMessage){0};
    AiConfig c = gemini_config();
    AiRequest r = {.config = &c, .model = c.model, .conversation = &conv, .max_tokens = 10};
    const JsonValue *v = body_json(&r, scratch.arena);
    const JsonValue *part = json_at(json_get(json_at(json_get(v, "contents"), 1), "parts"), 0);
    CHECK_STR(json_str(json_get(part, "thoughtSignature"), S("")), S("SIG"));
    CHECK_EQ(json_int(json_path(part, "functionCall.args.a"), 0), 1);
    model_stream_free(&s);
    ai_conversation_free(&conv);
    ai_config_free(&c);
    scratch_end(scratch);
}

// --- pictures --------------------------------------------------------------------------------

TEST(image_gen_settings) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    ai_config_load(&c, NULL);
    CHECK_EQ(c.image_provider, AI_IMAGE_NONE);
    ai_config_free(&c);
    ai_config_load(&c, json_parse(scratch.arena, S("{\"image_provider\":\"gemini\"}"), NULL));
    CHECK_EQ(c.image_provider, AI_IMAGE_GEMINI);
    CHECK_STR(str_from_cstr(c.image_model), S("gemini-3.1-flash-image"));
    CHECK_STR(str_from_cstr(c.image_api_key_env), S("GEMINI_API_KEY"));
    CHECK_STR(str_from_cstr(c.image_aspect_ratio), S("1:1"));
    ai_config_free(&c);
    ai_config_load(&c,
                   json_parse(scratch.arena,
                              S("{\"image_provider\":\"openai\",\"image_aspect_ratio\":\"16:9\","
                                "\"image_base_url\":\"http://127.0.0.1:1/v1/\"}"),
                              NULL));
    CHECK_EQ(c.image_provider, AI_IMAGE_OPENAI);
    CHECK_STR(str_from_cstr(c.image_model), S("gpt-image-2.6-flare"));
    CHECK_STR(str_from_cstr(c.image_api_key_env), S("OPENAI_API_KEY"));
    CHECK_STR(str_from_cstr(c.image_aspect_ratio), S("16:9"));
    CHECK_STR(str_from_cstr(c.image_base_url), S("http://127.0.0.1:1/v1"));
    ai_config_free(&c);
    // A shape that is not one is square.
    ai_config_load(&c, json_parse(scratch.arena, S("{\"image_aspect_ratio\":\"7:3\"}"), NULL));
    CHECK_STR(str_from_cstr(c.image_aspect_ratio), S("1:1"));
    ai_config_free(&c);
    // The agent's own key when it talks to Gemini too.
    ai_config_load(&c, json_parse(scratch.arena,
                                  S("{\"provider\":\"gemini\",\"api_key_env\":\"MY_GEMINI\","
                                    "\"image_provider\":\"gemini\"}"),
                                  NULL));
    CHECK_STR(str_from_cstr(c.image_api_key_env), S("MY_GEMINI"));
    ai_config_free(&c);
    scratch_end(scratch);
}

TEST(image_gen_ratios_and_sizes) {
    CHECK(image_gen_ratio_valid(S("16:9")));
    CHECK(image_gen_ratio_valid(S("21:9")));
    CHECK(!image_gen_ratio_valid(S("16:10")));
    CHECK(!image_gen_ratio_valid(S("")));
    CHECK_STR(str_from_cstr(image_gen_openai_size(S("1:1"))), S("1024x1024"));
    CHECK_STR(str_from_cstr(image_gen_openai_size(S("16:9"))), S("1536x1024"));
    CHECK_STR(str_from_cstr(image_gen_openai_size(S("9:16"))), S("1024x1536"));
}

TEST(image_gen_requests) {
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    ai_config_load(&c, json_parse(scratch.arena, S("{\"image_provider\":\"gemini\"}"), NULL));
    HttpRequest req;
    HttpHeader h[4];
    // No key: no request.
    free(c.image_api_key);
    c.image_api_key = NULL;
    CHECK(!image_gen_request(&c, S("a cat"), S("1:1"), scratch.arena, &req, h, 4));
    c.image_api_key = strdup("placeholder-key");
    CHECK(image_gen_request(&c, S("a cat"), S("4:3"), scratch.arena, &req, h, 4));
    CHECK_STR(req.url, S(GEMINI_BASE_URL "/v1beta/models/gemini-3.1-flash-image:generateContent"));
    const JsonValue *v = json_parse(scratch.arena, req.body, NULL);
    CHECK_STR(json_str(json_path(v, "generationConfig.imageConfig.aspectRatio"), S("")), S("4:3"));
    CHECK_EQ(json_path(v, "generationConfig.responseModalities")->item_count, 2);
    // A shape that is not one: the settings'.
    CHECK(image_gen_request(&c, S("a cat"), S("bogus"), scratch.arena, &req, h, 4));
    v = json_parse(scratch.arena, req.body, NULL);
    CHECK_STR(json_str(json_path(v, "generationConfig.imageConfig.aspectRatio"), S("")), S("1:1"));
    CHECK(!image_gen_request(&c, S(""), S("1:1"), scratch.arena, &req, h, 4));
    snprintf(c.image_model, sizeof c.image_model, "aA0zZ9._-");
    CHECK(image_gen_request(&c, S("a cat"), S("1:1"), scratch.arena, &req, h, 4));
    CHECK(str_find(req.url, S("/models/aA0zZ9._-:generateContent")) != STR_NPOS);
    snprintf(c.image_model, sizeof c.image_model, "../evil");
    CHECK(!image_gen_request(&c, S("a cat"), S("1:1"), scratch.arena, &req, h, 4));
    ai_config_free(&c);

    ai_config_load(&c, json_parse(scratch.arena, S("{\"image_provider\":\"openai\"}"), NULL));
    free(c.image_api_key);
    c.image_api_key = strdup("placeholder-key");
    CHECK(image_gen_request(&c, S("a dog"), S("9:16"), scratch.arena, &req, h, 4));
    CHECK_STR(req.url, S("https://api.openai.com/v1/images/generations"));
    v = json_parse(scratch.arena, req.body, NULL);
    CHECK_STR(json_str(json_get(v, "size"), S("")), S("1024x1536"));
    CHECK_STR(json_str(json_get(v, "model"), S("")), S("gpt-image-2.6-flare"));
    CHECK_STR(json_str(json_get(v, "prompt"), S("")), S("a dog"));
    bool bearer = false;
    for (u32 i = 0; i < req.header_count; i++)
        bearer |= str_eq(req.headers[i].name, S("Authorization")) &&
                  str_eq(req.headers[i].value, S("Bearer placeholder-key"));
    CHECK(bearer);
    ai_config_free(&c);
    scratch_end(scratch);
}

TEST(image_gen_answers) {
    ArenaMark scratch = scratch_begin(NULL);
    ImageResult img;
    Str error;
    // The PNG signature, in base64.
    CHECK(image_gen_parse(AI_IMAGE_GEMINI, 200,
                          S("{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"Here.\"},"
                            "{\"inlineData\":{\"mimeType\":\"image/png\",\"data\":"
                            "\"iVBORw0KGgo=\"}}]}}]}"),
                          scratch.arena, &img, &error));
    CHECK_STR(str_from_cstr(img.mime), S("image/png"));
    CHECK_EQ(img.bytes.len, 8);
    CHECK_STR(img.text, S("Here."));
    CHECK(image_gen_parse(AI_IMAGE_OPENAI, 200, S("{\"data\":[{\"b64_json\":\"/9j/4AAQ\"}]}"),
                          scratch.arena, &img, &error));
    CHECK_STR(str_from_cstr(img.mime), S("image/jpeg"));
    // What is not a picture.
    CHECK(!image_gen_parse(AI_IMAGE_OPENAI, 200, S("{\"data\":[{\"b64_json\":\"aGVsbG8=\"}]}"),
                           scratch.arena, &img, &error));
    CHECK(str_find(error, S("PNG")) != STR_NPOS);
    CHECK(!image_gen_parse(AI_IMAGE_OPENAI, 200, S("{\"data\":[{\"b64_json\":\"!!!\"}]}"),
                           scratch.arena, &img, &error));
    // Refusals and errors say why.
    CHECK(!image_gen_parse(AI_IMAGE_GEMINI, 200,
                           S("{\"promptFeedback\":{\"blockReason\":\"SAFETY\"}}"), scratch.arena,
                           &img, &error));
    CHECK(str_find(error, S("SAFETY")) != STR_NPOS);
    CHECK(!image_gen_parse(
        AI_IMAGE_GEMINI, 200,
        S("{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"I can't.\"}]}}]}"), scratch.arena,
        &img, &error));
    CHECK(str_find(error, S("I can't.")) != STR_NPOS);
    CHECK(!image_gen_parse(AI_IMAGE_OPENAI, 400, S("{\"error\":{\"message\":\"bad size\"}}"),
                           scratch.arena, &img, &error));
    CHECK(str_find(error, S("400")) != STR_NPOS && str_find(error, S("bad size")) != STR_NPOS);
    CHECK(!image_gen_parse(AI_IMAGE_GEMINI, 200, S("not json"), scratch.arena, &img, &error));
    // A long error is cut to 400 characters.
    Str long_error = str_fmt(scratch.arena, "{\"error\":{\"message\":\"%0500d\"}}", 1);
    CHECK(!image_gen_parse(AI_IMAGE_OPENAI, 500, long_error, scratch.arena, &img, &error));
    CHECK_EQ(error.len, strlen("the service answered 500: ") + 400);
    // What the model says is kept up to 4 KB, whole parts at a time.
    Str talk = str_fmt(scratch.arena,
                       "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"%03500d\"},"
                       "{\"text\":\"%03500d\"},{\"inlineData\":{\"mimeType\":\"image/png\","
                       "\"data\":\"iVBORw0KGgo=\"}}]}}]}",
                       1, 2);
    CHECK(image_gen_parse(AI_IMAGE_GEMINI, 200, talk, scratch.arena, &img, &error));
    CHECK_EQ(img.text.len, 3500 + 1 + 3500);
    scratch_end(scratch);
}

// A whole call, against a service played on the loopback.
TEST(image_gen_call) {
    HttpServer *server = http_serve_start(0, NULL, NULL);
    CHECK(server != NULL);
    if (!server) return;
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    ai_config_load(&c, json_parse(scratch.arena,
                                  str_fmt(scratch.arena,
                                          "{\"image_provider\":\"gemini\",\"image_base_url\":"
                                          "\"http://127.0.0.1:%u\"}",
                                          http_serve_port(server)),
                                  NULL));
    free(c.image_api_key);
    c.image_api_key = strdup("placeholder-key");
    ImageCall *call = image_gen_start(&c, S("a red square"), S("1:1"), NULL, NULL);
    u64 start = os_now_ns();
    Str key = S(""), path = S(""), prompt = S("");
    while (image_gen_poll(call) && os_now_ns() - start < 20000000000ull) {
        HttpServeRequest *r;
        u32 n = http_serve_poll(server, scratch.arena, &r);
        for (u32 i = 0; i < n; i++) {
            http_serve_header(&r[i], "x-goog-api-key", &key);
            path = r[i].path;
            const JsonValue *v = json_parse(scratch.arena, r[i].body, NULL);
            prompt = json_str(
                json_get(json_at(json_path(json_at(json_get(v, "contents"), 0), "parts"), 0),
                         "text"),
                S(""));
            http_serve_respond(server, r[i].client, 200, "application/json", NULL, 0,
                               S("{\"candidates\":[{\"content\":{\"parts\":[{\"inlineData\":{"
                                 "\"mimeType\":\"image/png\",\"data\":\"iVBORw0KGgo=\"}}]}}]}"));
        }
        os_sleep_ms(1);
    }
    CHECK_STR(key, S("placeholder-key"));
    CHECK_STR(path, S("/v1beta/models/gemini-3.1-flash-image:generateContent"));
    CHECK_STR(prompt, S("a red square"));
    ImageResult img;
    Str error;
    CHECK(image_gen_result(call, scratch.arena, &img, &error));
    CHECK_STR(str_from_cstr(img.mime), S("image/png"));
    image_gen_free(call);
    // Without a provider, it fails at the first poll.
    ai_config_free(&c);
    ai_config_load(&c, NULL);
    call = image_gen_start(&c, S("x"), S("1:1"), NULL, NULL);
    CHECK(!image_gen_poll(call));
    CHECK(!image_gen_result(call, scratch.arena, &img, &error));
    CHECK(str_find(error, S("ai.image_provider")) != STR_NPOS);
    image_gen_free(call);
    ai_config_free(&c);
    // A service that cannot be reached.
    ai_config_load(&c, json_parse(scratch.arena,
                                  S("{\"image_provider\":\"gemini\",\"image_base_url\":"
                                    "\"http://127.0.0.1:1\"}"),
                                  NULL));
    free(c.image_api_key);
    c.image_api_key = strdup("placeholder-key");
    call = image_gen_start(&c, S("x"), S("1:1"), NULL, NULL);
    start = os_now_ns();
    while (image_gen_poll(call) && os_now_ns() - start < 20000000000ull) os_sleep_ms(1);
    CHECK(!image_gen_result(call, scratch.arena, &img, &error));
    CHECK(error.len > 0);
    image_gen_free(call);
    ai_config_free(&c);
    scratch_end(scratch);
    http_serve_stop(server);
}

// A whole streamed answer of Gemini, through the same call every provider uses.
TEST(gemini_model_call) {
    HttpServer *server = http_serve_start(0, NULL, NULL);
    CHECK(server != NULL);
    if (!server) return;
    ArenaMark scratch = scratch_begin(NULL);
    AiConfig c = {0};
    ai_config_load(&c, json_parse(scratch.arena,
                                  str_fmt(scratch.arena,
                                          "{\"provider\":\"gemini\",\"base_url\":"
                                          "\"http://127.0.0.1:%u\",\"effort\":\"low\"}",
                                          http_serve_port(server)),
                                  NULL));
    free(c.api_key);
    c.api_key = strdup("placeholder-key");
    AiConversation conv = {0};
    ai_add_block(ai_add_message(&conv, false), AI_TEXT, S("say hello"), S(""), S(""), false);
    AiRequest r = {.config = &c, .model = c.model, .conversation = &conv, .max_tokens = 50};
    ModelCall *call = model_call_start(&r, NULL, NULL);
    u64 start = os_now_ns();
    Str target = S(""), level = S("");
    while (model_call_poll(call) && os_now_ns() - start < 20000000000ull) {
        HttpServeRequest *req;
        u32 n = http_serve_poll(server, scratch.arena, &req);
        for (u32 i = 0; i < n; i++) {
            target = req[i].target;
            const JsonValue *v = json_parse(scratch.arena, req[i].body, NULL);
            level = json_str(json_path(v, "generationConfig.thinkingConfig.thinkingLevel"), S(""));
            http_serve_respond(server, req[i].client, 200, "text/event-stream", NULL, 0,
                               S("data: {\"candidates\":[{\"content\":{\"parts\":[{\"text\":"
                                 "\"hel\"}]}}]}\r\n\r\ndata: {\"candidates\":[{\"content\":{"
                                 "\"parts\":[{\"text\":\"lo\"}]},\"finishReason\":\"STOP\"}],"
                                 "\"usageMetadata\":{\"promptTokenCount\":3,"
                                 "\"candidatesTokenCount\":2}}\r\n\r\n"));
        }
        os_sleep_ms(1);
    }
    CHECK_STR(target, S("/v1beta/models/gemini-3.8-flash:streamGenerateContent?alt=sse"));
    CHECK_STR(level, S("low"));
    CHECK(model_call_error(call) == NULL);
    ModelStream *s = model_call_stream(call);
    CHECK(s->done);
    CHECK_STR(str_from_cstr(s->stop_reason), S("end_turn"));
    CHECK(s->message.blocks.len == 1 && !strcmp(s->message.blocks.items[0].text, "hello"));
    model_call_free(call);
    ai_conversation_free(&conv);
    ai_config_free(&c);
    scratch_end(scratch);
    http_serve_stop(server);
}
