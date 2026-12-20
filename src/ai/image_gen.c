#include "ai/image_gen.h"

#include "base/base64.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_ratios[] = {"1:1", "2:3", "3:2",  "3:4",  "4:3",
                                       "4:5", "5:4", "9:16", "16:9", "21:9"};

bool image_gen_ratio_valid(Str ratio) {
    for (usize i = 0; i < ARRAY_LEN(k_ratios); i++)
        if (str_eq(ratio, str_from_cstr(k_ratios[i]))) return true;
    return false;
}

const char *image_gen_openai_size(Str ratio) {
    usize colon = str_find_char(ratio, ':');
    if (colon == STR_NPOS) return "1024x1024";
    u32 w = 0, h = 0;
    for (usize i = 0; i < colon; i++) w = w * 10 + (u32)(ratio.ptr[i] - '0');
    for (usize i = colon + 1; i < ratio.len; i++) h = h * 10 + (u32)(ratio.ptr[i] - '0');
    return w > h ? "1536x1024" : w < h ? "1024x1536" : "1024x1024";
}

static bool model_ok(const char *m) {
    if (!*m || strlen(m) > 120) return false;
    for (; *m; m++)
        if (!((*m >= 'a' && *m <= 'z') || (*m >= 'A' && *m <= 'Z') || (*m >= '0' && *m <= '9') ||
              *m == '.' || *m == '-' || *m == '_'))
            return false;
    return true;
}

bool image_gen_request(const AiConfig *c, Str prompt, Str ratio, Arena *arena, HttpRequest *out,
                       HttpHeader *headers, u32 header_cap) {
    ASSERT(header_cap >= 3);
    if (!c->image_provider || !c->image_api_key || !model_ok(c->image_model) || !prompt.len ||
        prompt.len > IMAGE_GEN_PROMPT_MAX)
        return false;
    if (!image_gen_ratio_valid(ratio)) ratio = str_from_cstr(c->image_aspect_ratio);
    ByteBuf body = {0};
    JsonWriter w = json_writer(&body);
    u32 n = 0;
    headers[n++] = (HttpHeader){S("Content-Type"), S("application/json")};
    headers[n++] = (HttpHeader){S("Accept"), S("application/json")};
    Str url;
    if (c->image_provider == AI_IMAGE_GEMINI) {
        url = str_fmt(arena, "%s/v1beta/models/%s:generateContent", c->image_base_url,
                      c->image_model);
        headers[n++] =
            (HttpHeader){S("x-goog-api-key"), str_dup(arena, str_from_cstr(c->image_api_key))};
        json_begin_object(&w);
        json_key(&w, "contents");
        json_begin_array(&w);
        json_begin_object(&w);
        json_key(&w, "role");
        json_write_str(&w, S("user"));
        json_key(&w, "parts");
        json_begin_array(&w);
        json_begin_object(&w);
        json_key(&w, "text");
        json_write_str(&w, prompt);
        json_end_object(&w);
        json_end_array(&w);
        json_end_object(&w);
        json_end_array(&w);
        json_key(&w, "generationConfig");
        json_begin_object(&w);
        json_key(&w, "responseModalities");
        json_write_raw(&w, S("[\"TEXT\",\"IMAGE\"]"));
        json_key(&w, "imageConfig");
        json_begin_object(&w);
        json_key(&w, "aspectRatio");
        json_write_str(&w, ratio);
        json_end_object(&w);
        json_end_object(&w);
        json_end_object(&w);
    } else {
        url = str_fmt(arena, "%s/images/generations", c->image_base_url);
        headers[n++] =
            (HttpHeader){S("Authorization"), str_fmt(arena, "Bearer %s", c->image_api_key)};
        json_begin_object(&w);
        json_key(&w, "model");
        json_write_str(&w, str_from_cstr(c->image_model));
        json_key(&w, "prompt");
        json_write_str(&w, prompt);
        json_key(&w, "n");
        json_write_int(&w, 1);
        json_key(&w, "size");
        json_write_str(&w, str_from_cstr(image_gen_openai_size(ratio)));
        json_key(&w, "output_format");
        json_write_str(&w, S("png"));
        json_end_object(&w);
    }
    *out = (HttpRequest){.method = "POST",
                         .url = url,
                         .headers = headers,
                         .header_count = n,
                         .body = str_dup(arena, (Str){(const char *)body.items, body.len}),
                         .body_limit = IMAGE_GEN_BODY_MAX,
                         .idle_timeout_ms = 180000};
    array_free(&body);
    return true;
}

// The type of a picture's file from its first bytes; NULL when it is none Wye shows.
static const char *picture_type(Str b) {
    const u8 *p = (const u8 *)b.ptr;
    if (b.len >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) return "image/png";
    // `>= 2` reads one byte past an answer of two, which is no picture either way.
    if (b.len >= 3 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff) // mutate: ignore (see above)
        return "image/jpeg";
    if (b.len >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4)) return "image/webp";
    return NULL;
}

static bool decode_picture(Str data, Arena *arena, ImageResult *out, Str *error) {
    if (!base64_decode(arena, data, &out->bytes)) {
        *error = S("the service's picture is not base64");
        return false;
    }
    out->mime = picture_type(out->bytes);
    if (!out->mime) {
        *error = S("the service's picture is not a PNG, JPEG or WebP file");
        return false;
    }
    return true;
}

bool image_gen_parse(AiImageProvider provider, int status, Str body, Arena *arena, ImageResult *out,
                     Str *error) {
    *out = (ImageResult){0};
    *error = S("");
    const JsonValue *v = json_parse(arena, body, NULL);
    Str why = json_str(json_path(v, "error.message"), json_str(json_get(v, "error"), S("")));
    if (status != 200 || !v || v->type != JSON_OBJECT) {
        *error = str_fmt(arena, "the service answered %d%s%.*s", status, why.len ? ": " : "",
                         (int)MIN(why.len, 400), why.ptr);
        return false;
    }
    if (provider == AI_IMAGE_OPENAI) {
        Str data = json_str(json_get(json_at(json_get(v, "data"), 0), "b64_json"), S(""));
        if (!data.len) {
            *error = S("the service's answer holds no picture");
            return false;
        }
        return decode_picture(data, arena, out, error);
    }
    Str blocked = json_str(json_path(v, "promptFeedback.blockReason"), S(""));
    const JsonValue *candidate = json_at(json_get(v, "candidates"), 0);
    const JsonValue *parts = json_path(candidate, "content.parts");
    Str said = S("");
    for (u32 i = 0; parts && parts->type == JSON_ARRAY && i < parts->item_count; i++) {
        const JsonValue *p = parts->items[i];
        if (json_bool(json_get(p, "thought"), false)) continue;
        const JsonValue *inline_data = json_get(p, "inlineData");
        if (!inline_data) inline_data = json_get(p, "inline_data");
        Str data = json_str(json_get(inline_data, "data"), S(""));
        if (data.len && !out->bytes.len) {
            if (!decode_picture(data, arena, out, error)) return false;
            continue;
        }
        Str text = json_str(json_get(p, "text"), S(""));
        if (text.len && said.len < KB(4))
            said = str_fmt(arena, "%.*s%s%.*s", STR_ARG(said), said.len ? "\n" : "",
                           (int)MIN(text.len, KB(4)), text.ptr);
    }
    out->text = said;
    if (out->bytes.len) return true;
    Str reason = json_str(json_get(candidate, "finishReason"), S(""));
    *error = blocked.len ? str_fmt(arena, "the service refused the description (%.*s)",
                                   (int)MIN(blocked.len, 40), blocked.ptr)
             : said.len  ? str_fmt(arena, "no picture came, only words: %.*s",
                                   (int)MIN(said.len, 300), said.ptr)
             : reason.len
                 ? str_fmt(arena, "no picture came (%.*s)", (int)MIN(reason.len, 40), reason.ptr)
                 : S("the service's answer holds no picture");
    return false;
}

struct ImageCall {
    HttpCall *http;
    AiImageProvider provider;
    ByteBuf body;
    bool over, too_large;
    char error[300]; // a request that could not be made
};

static void on_body(void *user, Str bytes) {
    ImageCall *c = user;
    if (c->body.len + bytes.len > IMAGE_GEN_BODY_MAX) {
        c->too_large = true;
        return;
    }
    array_append(&c->body, (const u8 *)bytes.ptr, bytes.len);
}

ImageCall *image_gen_start(const AiConfig *cfg, Str prompt, Str ratio, void (*wake)(void *user),
                           void *user) {
    ImageCall *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->provider = (AiImageProvider)cfg->image_provider;
    ArenaMark scratch = scratch_begin(NULL);
    HttpRequest req;
    HttpHeader headers[4];
    if (!image_gen_request(cfg, prompt, ratio, scratch.arena, &req, headers, ARRAY_LEN(headers))) {
        snprintf(c->error, sizeof c->error, "%s",
                 !cfg->image_provider  ? "no service makes pictures (ai.image_provider is \"none\")"
                 : !cfg->image_api_key ? "the pictures' key is not set in the environment"
                 : !prompt.len         ? "the description is empty"
                 : prompt.len > IMAGE_GEN_PROMPT_MAX ? "the description is too long"
                                                     : "the pictures' model cannot be asked");
        c->over = true;
    } else {
        c->http = http_start(&req, wake, user);
    }
    scratch_end(scratch);
    return c;
}

bool image_gen_poll(ImageCall *c) {
    if (c->over) return false;
    if (!http_poll(c->http, on_body, c)) c->over = true;
    return !c->over;
}

bool image_gen_result(ImageCall *c, Arena *arena, ImageResult *out, Str *error) {
    *out = (ImageResult){0};
    if (c->error[0]) {
        *error = str_dup(arena, str_from_cstr(c->error));
        return false;
    }
    if (http_error(c->http)) {
        *error = str_dup(arena, str_from_cstr(http_error(c->http)));
        return false;
    }
    if (c->too_large) {
        *error = S("the service's answer is too large");
        return false;
    }
    return image_gen_parse(c->provider, http_status(c->http),
                           (Str){(const char *)c->body.items, c->body.len}, arena, out, error);
}

void image_gen_free(ImageCall *c) {
    if (!c) return;
    http_free(c->http);
    array_free(&c->body);
    free(c);
}
