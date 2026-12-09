// The request to the speech recognition server, and its answer.
//
// whisper-server's /inference and OpenAI's /v1/audio/transcriptions both take the audio as
// multipart/form-data and answer {"text": "..."} when asked for JSON. They differ in a few
// fields: the second wants "model", and "auto" is said by leaving the language out.
#include "voice/voice.h"

#include "net/http.h"

#include <stdlib.h>
#include <string.h>

#define RESPONSE_LIMIT MB(1)

static void field(ByteBuf *b, Str boundary, const char *name, Str value) {
    ByteBuf *o = b;
    array_append(o, (const u8 *)"--", 2);
    array_append(o, (const u8 *)boundary.ptr, boundary.len);
    static const char a[] = "\r\nContent-Disposition: form-data; name=\"";
    array_append(o, (const u8 *)a, sizeof a - 1);
    array_append(o, (const u8 *)name, strlen(name));
    array_append(o, (const u8 *)"\"\r\n\r\n", 5);
    array_append(o, (const u8 *)value.ptr, value.len);
    array_append(o, (const u8 *)"\r\n", 2);
}

// A boundary that occurs nowhere in what it separates.
static Str pick_boundary(Arena *arena, const VoiceRequest *req) {
    for (u32 n = 0;; n++) {
        Str b = str_fmt(arena, "wye-voice-%08x%u", 0x5f3759dfu ^ (n * 2654435761u), n);
        if (str_find(req->wav, b) == STR_NPOS && str_find(req->prompt, b) == STR_NPOS) return b;
    }
}

void voice_build_body(const VoiceRequest *req, Arena *arena, Str *body, Str *content_type) {
    Str boundary = pick_boundary(arena, req);
    ByteBuf b = {0};
    bool api = req->engine == VOICE_ENGINE_API;
    bool auto_language = !req->language.len || str_eq(req->language, S("auto"));
    if (api) field(&b, boundary, "model", req->model);
    if (!api || !auto_language)
        field(&b, boundary, "language", auto_language ? S("auto") : req->language);
    field(&b, boundary, "response_format", S("json"));
    field(&b, boundary, "temperature", S("0"));
    if (req->prompt.len) field(&b, boundary, "prompt", req->prompt);
    // The file last: a server that streams the body has the options before the audio.
    Str head = str_fmt(arena,
                       "--%.*s\r\nContent-Disposition: form-data; name=\"file\"; "
                       "filename=\"audio.wav\"\r\nContent-Type: audio/wav\r\n\r\n",
                       STR_ARG(boundary));
    array_append(&b, (const u8 *)head.ptr, head.len);
    array_append(&b, (const u8 *)req->wav.ptr, req->wav.len);
    Str tail = str_fmt(arena, "\r\n--%.*s--\r\n", STR_ARG(boundary));
    array_append(&b, (const u8 *)tail.ptr, tail.len);
    *body = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    *content_type = str_fmt(arena, "multipart/form-data; boundary=%.*s", STR_ARG(boundary));
}

bool voice_parse_response(int status, Str body, Arena *arena, Str *text, Str *error) {
    *text = (Str){0};
    *error = (Str){0};
    const JsonValue *v = json_parse(arena, body, NULL);
    if (status >= 200 && status < 300) {
        const JsonValue *t = json_get(v, "text");
        if (t && t->type == JSON_STRING) {
            *text = str_trim(t->string);
            if (text->len > VOICE_TEXT_MAX) {
                // Never cut in the middle of a character.
                usize len = VOICE_TEXT_MAX;
                while (len && ((u8)text->ptr[len] & 0xC0) == 0x80) len--;
                text->len = len;
            }
            return true;
        }
        *error = S("the answer has no text");
        return false;
    }
    // {"error": "..."} (whisper-server) or {"error": {"message": "..."}} (OpenAI).
    const JsonValue *e = json_get(v, "error");
    Str message = e && e->type == JSON_STRING ? e->string : json_str(json_get(e, "message"), S(""));
    if (message.len > 300) message = str_sub(message, 0, 300);
    *error = message.len ? str_fmt(arena, "%d: %.*s", status, STR_ARG(message))
                         : str_fmt(arena, "the server answered %d", status);
    return false;
}

struct VoiceCall {
    HttpCall *http;
    ByteBuf body;
    bool over;
};

static void on_body(void *user, Str bytes) {
    VoiceCall *c = user;
    if (c->body.len + bytes.len <= RESPONSE_LIMIT)
        array_append(&c->body, (const u8 *)bytes.ptr, bytes.len);
}

VoiceCall *voice_call_start(const VoiceRequest *req, void (*wake)(void *user), void *user) {
    VoiceCall *c = calloc(1, sizeof *c);
    ASSERT(c);
    ArenaMark scratch = scratch_begin(NULL);
    Str body, type;
    voice_build_body(req, scratch.arena, &body, &type);
    HttpHeader headers[3];
    u32 n = 0;
    headers[n++] = (HttpHeader){S("Content-Type"), type};
    headers[n++] = (HttpHeader){S("Accept"), S("application/json")};
    if (req->api_key.len)
        headers[n++] = (HttpHeader){S("Authorization"),
                                    str_fmt(scratch.arena, "Bearer %.*s", STR_ARG(req->api_key))};
    HttpRequest http = {.method = "POST",
                        .url = req->url,
                        .headers = headers,
                        .header_count = n,
                        .body = body,
                        .body_limit = RESPONSE_LIMIT,
                        .idle_timeout_ms = VOICE_TIMEOUT_MS,
                        .via_curl = req->via_curl};
    c->http = http_start(&http, wake, user);
    // The key was in the scratch arena only; it is copied into the call's request.
    memset((void *)headers[n - 1].value.ptr, 0, req->api_key.len ? headers[n - 1].value.len : 0);
    scratch_end(scratch);
    return c;
}

bool voice_call_poll(VoiceCall *c, Arena *arena, Str *text, Str *error) {
    *text = (Str){0};
    *error = (Str){0};
    if (!c->over && http_poll(c->http, on_body, c)) return false;
    c->over = true;
    const char *failed = http_error(c->http);
    if (failed) {
        *error = str_fmt(arena, "%s", failed);
        return true;
    }
    voice_parse_response(http_status(c->http), (Str){(const char *)c->body.items, c->body.len},
                         arena, text, error);
    return true;
}

int voice_call_status(const VoiceCall *c) {
    return http_status(c->http);
}

void voice_call_free(VoiceCall *c) {
    if (!c) return;
    http_free(c->http);
    array_free(&c->body);
    free(c);
}
