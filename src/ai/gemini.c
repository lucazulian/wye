#include "ai/gemini.h"

#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GENERATED_ID "gemini_call_" // an id Wye gave a call that came without one

static bool starts(const char *s, const char *prefix) {
    return !strncmp(s, prefix, strlen(prefix));
}

// --- the request --------------------------------------------------------------------------------

Str gemini_url(const AiConfig *c, const char *model, Arena *arena) {
    Str m = str_from_cstr(model);
    if (str_starts_with(m, S("models/"))) m = str_sub(m, 7, m.len);
    if (!m.len || m.len > 120) return S("");
    for (usize i = 0; i < m.len; i++) {
        char ch = m.ptr[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '.' || ch == '-' || ch == '_'))
            return S("");
    }
    return str_fmt(arena, "%s/v1beta/models/%.*s:streamGenerateContent?alt=sse", c->base_url,
                   STR_ARG(m));
}

Str gemini_thinking(Arena *arena, const char *model, const char *effort, bool completion) {
    if (starts(model, "models/")) model += 7;
    // Before Gemini 3 thinking was a budget of tokens; a level is refused there.
    bool budget = starts(model, "gemini-2.") || starts(model, "gemini-1.");
    bool pro = strstr(model, "-pro") != NULL;
    if (completion) {
        if (budget) return pro ? S("{\"thinkingBudget\":128}") : S("{\"thinkingBudget\":0}");
        return pro ? S("{\"thinkingLevel\":\"low\"}") : S("{\"thinkingLevel\":\"minimal\"}");
    }
    if (!effort[0]) return S("");
    if (budget) {
        static const struct {
            const char *effort;
            u32 tokens;
        } k_budgets[] = {
            {"low", 1024}, {"medium", 8192}, {"high", 16384}, {"xhigh", 24576}, {"max", 32768}};
        for (usize i = 0; i < ARRAY_LEN(k_budgets); i++)
            if (!strcmp(effort, k_budgets[i].effort))
                return str_fmt(arena, "{\"thinkingBudget\":%u}",
                               pro ? k_budgets[i].tokens : MIN(k_budgets[i].tokens, 24576u));
        return S("");
    }
    const char *level = !strcmp(effort, "max") ? "xhigh" : effort;
    if (strcmp(level, "low") && strcmp(level, "medium") && strcmp(level, "high") &&
        strcmp(level, "xhigh"))
        return S("");
    return str_fmt(arena, "{\"thinkingLevel\":\"%s\"}", level);
}

// The name of the call a result answers: results carry only the call's id.
static Str call_name(const AiConversation *c, const char *id) {
    for (usize i = c->messages.len; i-- > 0;) {
        const AiMessage *m = &c->messages.items[i];
        // `<=` reads the array's spare room, unseen by ASan, where no id matches.
        for (usize k = 0; k < m->blocks.len; k++) { // mutate: ignore (see above)
            const AiBlock *b = &m->blocks.items[k];
            if (b->kind == AI_TOOL_USE && !strcmp(b->id, id)) return str_from_cstr(b->name);
        }
    }
    return S("unknown");
}

static void write_signature(JsonWriter *w, const AiBlock *b) {
    if (!b->signature || !b->signature[0]) return;
    json_key(w, "thoughtSignature");
    json_write_str(w, str_from_cstr(b->signature));
}

// A picture or a document the person sent, kept as Anthropic's block, as inlineData; false when
// it is not one.
static bool write_file(JsonWriter *w, const AiBlock *b) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, str_from_cstr(b->text), NULL);
    Str type = json_str(json_path(v, "source.media_type"), S(""));
    Str data = json_str(json_path(v, "source.data"), S(""));
    bool ok =
        type.len && data.len && str_eq(json_str(json_path(v, "source.type"), S("")), S("base64"));
    if (ok) {
        json_begin_object(w);
        json_key(w, "inlineData");
        json_begin_object(w);
        json_key(w, "mimeType");
        json_write_str(w, type);
        json_key(w, "data");
        json_write_str(w, data);
        json_end_object(w);
        json_end_object(w);
    }
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
    return ok;
}

// A tool's input as an object, whatever was kept of it.
static void write_args(JsonWriter *w, const char *json) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, str_from_cstr(json), NULL);
    if (v && v->type == JSON_OBJECT)
        json_write_value(w, v);
    else
        json_write_raw(w, S("{}"));
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
}

static bool writes_part(const AiBlock *b) {
    if (b->kind != AI_OPAQUE) return b->kind != AI_TEXT || (b->text && b->text[0]) || b->signature;
    return !strcmp(b->name, "gemini_part") || !strcmp(b->name, "image") ||
           !strcmp(b->name, "document");
}

static void write_part(JsonWriter *w, const AiConversation *c, const AiBlock *b) {
    switch (b->kind) {
    case AI_TEXT:
        json_begin_object(w);
        json_key(w, "text");
        json_write_str(w, str_from_cstr(b->text));
        write_signature(w, b);
        json_end_object(w);
        break;
    case AI_TOOL_USE:
        json_begin_object(w);
        json_key(w, "functionCall");
        json_begin_object(w);
        json_key(w, "name");
        json_write_str(w, str_from_cstr(b->name));
        json_key(w, "args");
        write_args(w, b->text);
        if (!starts(b->id, GENERATED_ID)) {
            json_key(w, "id");
            json_write_str(w, str_from_cstr(b->id));
        }
        json_end_object(w);
        write_signature(w, b);
        json_end_object(w);
        break;
    case AI_TOOL_RESULT:
        json_begin_object(w);
        json_key(w, "functionResponse");
        json_begin_object(w);
        json_key(w, "name");
        json_write_str(w, call_name(c, b->id));
        if (!starts(b->id, GENERATED_ID)) {
            json_key(w, "id");
            json_write_str(w, str_from_cstr(b->id));
        }
        json_key(w, "response");
        json_begin_object(w);
        json_key(w, b->is_error ? "error" : "result");
        json_write_str(w, str_from_cstr(b->text));
        json_end_object(w);
        json_end_object(w);
        json_end_object(w);
        break;
    case AI_OPAQUE:
        if (!strcmp(b->name, "gemini_part")) {
            json_write_raw(w, str_from_cstr(b->text));
        } else if (!write_file(w, b)) {
            json_begin_object(w);
            json_key(w, "text");
            json_write_str(w, S("[a file that could not be sent]"));
            json_end_object(w);
        }
        break;
    }
}

void gemini_body(const AiRequest *r, JsonWriter *w) {
    json_begin_object(w);
    if (r->system.len) {
        json_key(w, "systemInstruction");
        json_begin_object(w);
        json_key(w, "parts");
        json_begin_array(w);
        json_begin_object(w);
        json_key(w, "text");
        json_write_str(w, r->system);
        json_end_object(w);
        json_end_array(w);
        json_end_object(w);
    }
    if (r->tool_count) {
        json_key(w, "tools");
        json_begin_array(w);
        json_begin_object(w);
        json_key(w, "functionDeclarations");
        json_begin_array(w);
        for (u32 i = 0; i < r->tool_count; i++) {
            json_begin_object(w);
            json_key(w, "name");
            json_write_str(w, r->tools[i].name);
            json_key(w, "description");
            json_write_str(w, r->tools[i].description);
            // A JSON Schema as it is, rather than the OpenAPI subset "parameters" takes.
            json_key(w, "parametersJsonSchema");
            json_write_raw(w, r->tools[i].schema);
            json_end_object(w);
        }
        json_end_array(w);
        json_end_object(w);
        json_end_array(w);
    }
    json_key(w, "contents");
    json_begin_array(w);
    for (usize i = 0; i < r->conversation->messages.len; i++) {
        const AiMessage *m = &r->conversation->messages.items[i];
        u32 parts = 0;
        for (usize k = 0; k < m->blocks.len; k++) parts += writes_part(&m->blocks.items[k]);
        if (!parts) continue; // a turn without parts is refused
        json_begin_object(w);
        json_key(w, "role");
        json_write_str(w, m->assistant ? S("model") : S("user"));
        json_key(w, "parts");
        json_begin_array(w);
        for (usize k = 0; k < m->blocks.len; k++)
            if (writes_part(&m->blocks.items[k]))
                write_part(w, r->conversation, &m->blocks.items[k]);
        json_end_array(w);
        json_end_object(w);
    }
    json_end_array(w);
    json_key(w, "generationConfig");
    json_begin_object(w);
    json_key(w, "maxOutputTokens");
    json_write_int(w, r->max_tokens);
    ArenaMark scratch = scratch_begin(NULL);
    Str thinking = gemini_thinking(scratch.arena, r->model, r->config->effort, r->completion);
    if (thinking.len) {
        json_key(w, "thinkingConfig");
        json_write_raw(w, thinking);
    }
    scratch_end(scratch);
    json_end_object(w);
    json_end_object(w);
}

// --- the answer ---------------------------------------------------------------------------------

static void fail(ModelStream *s, Str why) {
    if (!s->error[0])
        snprintf(s->error, sizeof s->error, "%.*s", (int)MIN(why.len, sizeof s->error - 1),
                 why.ptr);
    if (!s->error[0]) snprintf(s->error, sizeof s->error, "the model reported an error");
    s->done = true;
}

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

static AiPartial *new_partial(ModelStream *s, AiBlockKind kind) {
    if (s->partials.len >= AI_MAX_BLOCKS) {
        fail(s, S("malformed answer: too many parts"));
        return NULL;
    }
    AiPartial p = {.kind = kind};
    array_push(&s->partials, p);
    return &array_last(&s->partials);
}

static void sign(AiPartial *p, Str signature) {
    if (!signature.len || signature.len > MB(1)) return;
    array_clear(&p->extra);
    array_append(&p->extra, (const u8 *)signature.ptr, signature.len);
}

static void opaque_part(ModelStream *s, const JsonValue *part) {
    AiPartial *p = new_partial(s, AI_OPAQUE);
    if (!p) return;
    p->name = dup_str(S("gemini_part"));
    JsonWriter w = json_writer(&p->text);
    json_write_value(&w, part);
}

static void on_part(ModelStream *s, const JsonValue *part) {
    if (!part || part->type != JSON_OBJECT) return;
    Str signature = json_str(json_get(part, "thoughtSignature"), S(""));
    const JsonValue *call = json_get(part, "functionCall");
    const JsonValue *text = json_get(part, "text");
    AiPartial *last = s->partials.len ? &array_last(&s->partials) : NULL;
    if (call && call->type == JSON_OBJECT) {
        Str name = json_str(json_get(call, "name"), S(""));
        if (!name.len || name.len > 128) {
            fail(s, S("malformed answer: a function call without its name"));
            return;
        }
        AiPartial *p = new_partial(s, AI_TOOL_USE);
        if (!p) return;
        Str id = json_str(json_get(call, "id"), S(""));
        char made[40];
        snprintf(made, sizeof made, GENERATED_ID "%zu", s->partials.len);
        p->id = dup_str(id.len && id.len <= 256 ? id : str_from_cstr(made));
        p->name = dup_str(name);
        const JsonValue *args = json_get(call, "args");
        if (args && args->type == JSON_OBJECT) { // without them, the call's input is "{}"
            JsonWriter w = json_writer(&p->text);
            json_write_value(&w, args);
        }
        rate_text(&s->meter, (Str){(const char *)p->text.items, p->text.len}, os_now_ns());
        sign(p, signature);
        if (s->on_tool) s->on_tool(s->user, name);
    } else if (json_bool(json_get(part, "thought"), false)) {
        // A summary of the model's thinking: not asked for, but sent back as it came.
        rate_text(&s->meter, json_str(text, S(" ")), os_now_ns());
        opaque_part(s, part);
    } else if (text && text->type == JSON_STRING) {
        Str t = text->string;
        if (!t.len && signature.len && last) {
            sign(last, signature); // a signature alone closes what came before
            return;
        }
        rate_text(&s->meter, t.len ? t : S(" "), os_now_ns());
        AiPartial *p =
            last && last->kind == AI_TEXT && !last->extra.len ? last : new_partial(s, AI_TEXT);
        if (!p) return;
        array_append(&p->text, (const u8 *)t.ptr, t.len);
        sign(p, signature);
        if (s->on_text && t.len) s->on_text(s->user, t);
    } else {
        // A picture, code it ran, something newer: kept as it came.
        opaque_part(s, part);
    }
}

static const char *finish_reason(Str r, bool *malformed) {
    *malformed = false;
    if (str_eq(r, S("STOP"))) return "end_turn";
    if (str_eq(r, S("MAX_TOKENS"))) return "max_tokens";
    static const char *const k_refused[] = {"SAFETY",
                                            "RECITATION",
                                            "BLOCKLIST",
                                            "PROHIBITED_CONTENT",
                                            "SPII",
                                            "IMAGE_SAFETY",
                                            "IMAGE_PROHIBITED_CONTENT",
                                            "IMAGE_RECITATION"};
    for (usize i = 0; i < ARRAY_LEN(k_refused); i++)
        if (str_eq(r, str_from_cstr(k_refused[i]))) return "refusal";
    static const char *const k_malformed[] = {"MALFORMED_FUNCTION_CALL", "UNEXPECTED_TOOL_CALL",
                                              "TOO_MANY_TOOL_CALLS", "MISSING_THOUGHT_SIGNATURE",
                                              "MALFORMED_RESPONSE"};
    for (usize i = 0; i < ARRAY_LEN(k_malformed); i++)
        if (str_eq(r, str_from_cstr(k_malformed[i]))) *malformed = true;
    return "end_turn";
}

void gemini_event(ModelStream *s, const JsonValue *v) {
    const JsonValue *err = json_get(v, "error");
    if (err) {
        ArenaMark scratch = scratch_begin(NULL);
        fail(s, str_fmt(scratch.arena, "%.*s: %.*s",
                        STR_ARG(json_str(json_get(err, "status"), S("error"))),
                        STR_ARG(json_str(json_get(err, "message"), S("")))));
        scratch_end(scratch);
        return;
    }
    const JsonValue *usage = json_get(v, "usageMetadata");
    if (usage && usage->type == JSON_OBJECT) {
        // Counts are of the whole answer so far: the last ones are the answer's.
        i64 prompt = MAX(json_int(json_get(usage, "promptTokenCount"), 0), 0);
        i64 cached = MAX(json_int(json_get(usage, "cachedContentTokenCount"), 0), 0);
        i64 out = MAX(json_int(json_get(usage, "candidatesTokenCount"), 0), 0) +
                  MAX(json_int(json_get(usage, "thoughtsTokenCount"), 0), 0);
        s->cache_read = (u64)MIN(cached, prompt);
        s->input_tokens = (u64)(prompt - MIN(cached, prompt));
        s->output_tokens = (u64)out;
    }
    Str blocked = json_str(json_path(v, "promptFeedback.blockReason"), S(""));
    if (blocked.len) {
        snprintf(s->stop_reason, sizeof s->stop_reason, "refusal");
        return;
    }
    const JsonValue *candidate = json_at(json_get(v, "candidates"), 0);
    const JsonValue *parts = json_path(candidate, "content.parts");
    for (u32 i = 0; parts && parts->type == JSON_ARRAY && i < parts->item_count && !s->done; i++)
        on_part(s, parts->items[i]);
    Str reason = json_str(json_get(candidate, "finishReason"), S(""));
    if (reason.len && !s->done) {
        bool malformed;
        const char *stop = finish_reason(reason, &malformed);
        if (malformed) {
            ArenaMark scratch = scratch_begin(NULL);
            fail(s, str_fmt(scratch.arena, "the model's answer could not be used (%.*s)",
                            (int)MIN(reason.len, 40), reason.ptr));
            scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory)
            return;
        }
        snprintf(s->stop_reason, sizeof s->stop_reason, "%s", stop);
    }
}
