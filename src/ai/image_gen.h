// ai/image_gen: pictures made by a model from a description, for the agent's generate_image
// tool. Headless.
//
// Two services: Gemini's image models (generateContent with responseModalities TEXT and IMAGE,
// the picture coming back as inlineData), and OpenAI's Images API (images/generations, the
// picture coming back as b64_json). Who is asked, with which model and key, is the agent's
// configuration (AiConfig.image_*). What the service answers is hostile input: the body is
// bounded and the picture must decode and be a PNG, JPEG or WebP file.
#ifndef WYE_AI_IMAGE_GEN_H
#define WYE_AI_IMAGE_GEN_H

#include "ai/provider.h"

#define IMAGE_GEN_BODY_MAX MB(64) // a picture of 4K, in base64, with room to spare
#define IMAGE_GEN_PROMPT_MAX 32000

// Whether `ratio` is one of the shapes a picture may be asked in ("1:1", "16:9"...).
bool image_gen_ratio_valid(Str ratio);
// The size OpenAI is asked for, for a shape: square, landscape or portrait.
const char *image_gen_openai_size(Str ratio);

// The request: where it goes, its body and its headers (in arena). False when the configuration
// cannot make one (no provider, no key, a model name that cannot be in an address).
bool image_gen_request(const AiConfig *c, Str prompt, Str ratio, Arena *arena, HttpRequest *out,
                       HttpHeader *headers, u32 header_cap);

typedef struct ImageResult {
    Str bytes;        // the picture's file, decoded
    const char *mime; // "image/png", "image/jpeg" or "image/webp"
    Str text;         // what the model said with it, if anything
} ImageResult;

// Reads a whole answer with HTTP status `status`. False with *error when it holds no picture
// (a refusal, an error, a picture that is not one).
bool image_gen_parse(AiImageProvider provider, int status, Str body, Arena *arena, ImageResult *out,
                     Str *error);

typedef struct ImageCall ImageCall;
// Never NULL: a request that cannot be made fails at the first poll.
ImageCall *image_gen_start(const AiConfig *c, Str prompt, Str ratio, void (*wake)(void *user),
                           void *user);
// Main thread. False once it is over.
bool image_gen_poll(ImageCall *call);
// Once over: the picture, or why there is none, in arena.
bool image_gen_result(ImageCall *call, Arena *arena, ImageResult *out, Str *error);
void image_gen_free(ImageCall *call);

#endif
