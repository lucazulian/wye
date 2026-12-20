// ai/gemini: Google's Gemini API (generateContent, streamed as server-sent events), as one of
// the providers of ai/provider.h. Headless.
//
// The conversation is written as Gemini's "contents": the person's turns as "user", the
// model's as "model", a tool call as a functionCall part and its result as a functionResponse
// part named after the call. Pictures and PDF documents go as inlineData. The thought
// signatures Gemini puts on parts (a functionCall's above all) are kept on the block they came
// with (AiBlock.signature) and sent back with it, as the API requires; parts Wye has no use
// for are kept as they came and sent back unchanged.
#ifndef WYE_AI_GEMINI_H
#define WYE_AI_GEMINI_H

#include "ai/provider.h"

#define GEMINI_BASE_URL "https://generativelanguage.googleapis.com"

// The request's body.
void gemini_body(const AiRequest *r, JsonWriter *w);
// Where it goes: base_url/v1beta/models/MODEL:streamGenerateContent?alt=sse. A model name that
// is not letters, digits, ".", "-" and "_" (after an optional "models/") gives "".
Str gemini_url(const AiConfig *c, const char *model, Arena *arena);
// One event of the stream, already parsed.
void gemini_event(ModelStream *s, const JsonValue *v);

// The thinking asked of a model for an effort ("", low...max), as generationConfig's
// thinkingConfig, or "" for none: a level for Gemini 3 and later, a budget of tokens for the
// models before; for a completion, as little as the model allows.
Str gemini_thinking(Arena *arena, const char *model, const char *effort, bool completion);

#endif
