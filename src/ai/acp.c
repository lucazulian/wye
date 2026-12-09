#include "ai/acp.h"

#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

#define START_TIMEOUT_NS 60000000000ull

// How the agent lets the model be chosen: a configuration option of category
// "model" (the protocol's way), or the older "models" list of some agents.
typedef enum ModelWay { MODELS_NONE, MODELS_CONFIG, MODELS_LIST } ModelWay;

struct AcpAgent {
    char name[64];
    const ToolEnv *env;
    RpcPeer peer;
    AcpState state;
    char error[240];
    char session[256];
    i64 init_id, session_id, prompt_id;
    u64 started_ns;
    char *queued, *queued_shown;     // said before the session was open: the prompt, as JSON
    MessageQueue queue;              // said while a prompt was being answered
    bool go_on;                      // the turn was cancelled to send the next message at once
    bool images_known, takes_images; // promptCapabilities.image, once initialize answered
    Transcript transcript;
    AcpQuestion question;
    char *question_id; // the JSON of the request's id
    u64 questions;
    AcpModels models;
    ModelWay model_way;
    char model_option[96]; // the configuration option's id
    i64 model_request;
    i32 model_wanted; // asked for, not yet confirmed; -1 for none
    AcpOption options[ACP_MAX_OPTIONS];
    u32 option_count;
    i64 option_request;
    i32 option_wanted, option_value; // asked for, not yet confirmed
    AiUsage usage;
    RateMeter meter; // of the turn under way
    u64 chars_done;  // written in the turns before
    f64 last_rate;
};

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

static void copy(char *out, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    memcpy(out, s.ptr, n);
    out[n] = 0;
}

static void failed(AcpAgent *a, const char *why) {
    if (a->state == ACP_FAILED) return;
    a->state = ACP_FAILED;
    snprintf(a->error, sizeof a->error, "%s", why);
    transcript_add(&a->transcript, NOTE_ERROR, str_from_cstr(a->error));
    a->question.request = 0;
}

AcpAgent *acp_start(const char *name, char *const argv[], char *const env_vars[],
                    const ToolEnv *env, const char *log, void (*wake)(void *user), void *user) {
    AcpAgent *a = calloc(1, sizeof *a);
    ASSERT(a);
    snprintf(a->name, sizeof a->name, "%s", name);
    a->env = env;
    a->started_ns = os_now_ns();
    a->models.current = -1;
    a->model_wanted = -1;
    if (!argv || !argv[0] ||
        !rpc_peer_start(&a->peer, argv, env_vars, env->root, log, wake, user)) {
        failed(a, "the agent's program cannot be started");
        return a;
    }
    // Wye lends its files; it has no terminal to lend.
    a->init_id = rpc_peer_request(
        &a->peer, "initialize",
        S("{\"protocolVersion\":1,\"clientCapabilities\":{\"fs\":{\"readTextFile\":true,"
          "\"writeTextFile\":true},\"terminal\":false},"
          "\"clientInfo\":{\"name\":\"wye\",\"title\":\"Wye\",\"version\":\"0.9\"}}"));
    return a;
}

void acp_stop(AcpAgent *a) {
    if (!a) return;
    rpc_peer_stop(&a->peer);
    transcript_clear(&a->transcript);
    queue_clear(&a->queue);
    free(a->queued);
    free(a->queued_shown);
    free(a->question_id);
    free(a);
}

// The prompt's content blocks, as a JSON array: the images, then the text.
static char *prompt_blocks(Str text, const AcpImage *images, u32 count) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (u32 i = 0; i < count; i++) {
        json_begin_object(&w);
        json_key(&w, "type");
        json_write_str(&w, S("image"));
        json_key(&w, "mimeType");
        json_write_str(&w, str_from_cstr(images[i].mime));
        json_key(&w, "data");
        json_write_str(&w, images[i].data);
        json_end_object(&w);
    }
    json_begin_object(&w);
    json_key(&w, "type");
    json_write_str(&w, S("text"));
    json_key(&w, "text");
    json_write_str(&w, text);
    json_end_object(&w);
    json_end_array(&w);
    array_push(&out, 0);
    return (char *)out.items;
}

static void send_prompt(AcpAgent *a, const char *blocks) {
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    json_key(&w, "sessionId");
    json_write_str(&w, str_from_cstr(a->session));
    json_key(&w, "prompt");
    json_write_raw(&w, str_from_cstr(blocks));
    json_end_object(&w);
    a->prompt_id =
        rpc_peer_request(&a->peer, "session/prompt", (Str){(const char *)params.items, params.len});
    array_free(&params);
    a->state = ACP_WORKING;
    a->meter = (RateMeter){0};
}

// --- models and usage ------------------------------------------------------------------------

static void copy_field(char *out, usize cap, const JsonValue *v) {
    Str s = json_str(v, S(""));
    copy(out, cap, str_sub(s, 0, MIN(MIN(str_find_char(s, '\n'), s.len), cap - 1)));
}

static void add_model(AcpModels *m, const JsonValue *value, const JsonValue *name,
                      const JsonValue *description) {
    Str v = json_str(value, S(""));
    if (!v.len || v.len >= sizeof m->items[0].value || m->count >= ACP_MAX_MODELS) return;
    copy(m->items[m->count].value, sizeof m->items[0].value, v);
    copy_field(m->items[m->count].name, sizeof m->items[0].name, name ? name : value);
    if (!m->items[m->count].name[0]) copy(m->items[m->count].name, sizeof m->items[0].name, v);
    copy_field(m->items[m->count].description, sizeof m->items[0].description, description);
    m->count++;
}

static void set_current(AcpModels *m, Str value) {
    m->current = -1;
    for (u32 i = 0; i < m->count; i++)
        if (str_eq(str_from_cstr(m->items[i].value), value)) m->current = (i32)i;
}

// configOptions: the first option of category "model" is the choice of model.
// Options may come in groups.
static void read_choices(const JsonValue *o, AcpModels *out) {
    AcpModels m = {.current = -1};
    const JsonValue *list = json_get(o, "options");
    for (u32 k = 0; list && list->type == JSON_ARRAY && k < list->item_count; k++) {
        const JsonValue *item = list->items[k];
        const JsonValue *group = json_get(item, "options");
        if (group && group->type == JSON_ARRAY) {
            for (u32 g = 0; g < group->item_count; g++)
                add_model(&m, json_get(group->items[g], "value"), json_get(group->items[g], "name"),
                          json_get(group->items[g], "description"));
        } else {
            add_model(&m, json_get(item, "value"), json_get(item, "name"),
                      json_get(item, "description"));
        }
    }
    set_current(&m, json_str(json_get(o, "currentValue"), S("")));
    *out = m;
}

static void read_config_options(AcpAgent *a, const JsonValue *options) {
    if (!options || options->type != JSON_ARRAY) return;
    // Every choice but the model's, which has a place of its own.
    bool model_seen = false;
    a->option_count = 0;
    for (u32 i = 0; i < options->item_count && a->option_count < ACP_MAX_OPTIONS; i++) {
        const JsonValue *o = options->items[i];
        Str id = json_str(json_get(o, "id"), S(""));
        Str type = json_str(json_get(o, "type"), S("select"));
        bool model = str_eq(json_str(json_get(o, "category"), S("")), S("model"));
        if (model && !model_seen) {
            model_seen = true;
            continue;
        }
        if (!id.len || id.len >= sizeof a->options[0].id || !str_eq(type, S("select"))) continue;
        AcpOption *opt = &a->options[a->option_count];
        *opt = (AcpOption){0};
        copy(opt->id, sizeof opt->id, id);
        copy_field(opt->name, sizeof opt->name, json_get(o, "name"));
        if (!opt->name[0]) copy(opt->name, sizeof opt->name, id);
        copy_field(opt->category, sizeof opt->category, json_get(o, "category"));
        read_choices(o, &opt->choices);
        if (opt->choices.count) a->option_count++;
    }
    a->transcript.revision++;
    for (u32 i = 0; i < options->item_count; i++) {
        const JsonValue *o = options->items[i];
        if (!str_eq(json_str(json_get(o, "category"), S("")), S("model"))) continue;
        Str id = json_str(json_get(o, "id"), S(""));
        if (!id.len || id.len >= sizeof a->model_option) continue;
        AcpModels m = {.current = -1};
        const JsonValue *list = json_get(o, "options");
        for (u32 k = 0; list && list->type == JSON_ARRAY && k < list->item_count; k++) {
            const JsonValue *item = list->items[k];
            const JsonValue *group = json_get(item, "options");
            if (group && group->type == JSON_ARRAY) {
                for (u32 g = 0; g < group->item_count; g++)
                    add_model(&m, json_get(group->items[g], "value"),
                              json_get(group->items[g], "name"),
                              json_get(group->items[g], "description"));
            } else {
                add_model(&m, json_get(item, "value"), json_get(item, "name"),
                          json_get(item, "description"));
            }
        }
        set_current(&m, json_str(json_get(o, "currentValue"), S("")));
        a->models = m;
        a->model_way = MODELS_CONFIG;
        copy(a->model_option, sizeof a->model_option, id);
        a->transcript.revision++;
        return;
    }
}

// The older shape: { availableModels: [{ modelId, name, description }], currentModelId }.
static void read_models_list(AcpAgent *a, const JsonValue *models) {
    const JsonValue *list = json_get(models, "availableModels");
    if (!list || list->type != JSON_ARRAY || a->model_way == MODELS_CONFIG) return;
    AcpModels m = {.current = -1};
    for (u32 i = 0; i < list->item_count; i++)
        add_model(&m, json_get(list->items[i], "modelId"), json_get(list->items[i], "name"),
                  json_get(list->items[i], "description"));
    set_current(&m, json_str(json_get(models, "currentModelId"), S("")));
    a->models = m;
    a->model_way = MODELS_LIST;
    a->transcript.revision++;
}

const AcpModels *acp_models(const AcpAgent *a) {
    return &a->models;
}

const AcpOption *acp_options(const AcpAgent *a, u32 *count) {
    *count = a->option_count;
    return a->options;
}

bool acp_set_option(AcpAgent *a, const char *id, const char *value) {
    i32 which = -1, index = -1;
    for (u32 i = 0; i < a->option_count; i++)
        if (!strcmp(a->options[i].id, id)) which = (i32)i;
    for (u32 k = 0; which >= 0 && k < a->options[which].choices.count; k++)
        if (!strcmp(a->options[which].choices.items[k].value, value)) index = (i32)k;
    if (index < 0 || !a->session[0] || a->state == ACP_FAILED) return false;
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    json_key(&w, "sessionId");
    json_write_str(&w, str_from_cstr(a->session));
    json_key(&w, "configId");
    json_write_str(&w, str_from_cstr(id));
    json_key(&w, "value");
    json_write_str(&w, str_from_cstr(value));
    json_end_object(&w);
    a->option_request = rpc_peer_request(&a->peer, "session/set_config_option",
                                         (Str){(const char *)params.items, params.len});
    array_free(&params);
    a->option_wanted = which;
    a->option_value = index;
    return true;
}

bool acp_set_model(AcpAgent *a, const char *value) {
    i32 index = -1;
    for (u32 i = 0; i < a->models.count; i++)
        if (!strcmp(a->models.items[i].value, value)) index = (i32)i;
    if (index < 0 || !a->session[0] || a->state == ACP_FAILED) return false;
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    json_key(&w, "sessionId");
    json_write_str(&w, str_from_cstr(a->session));
    if (a->model_way == MODELS_CONFIG) {
        json_key(&w, "configId");
        json_write_str(&w, str_from_cstr(a->model_option));
        json_key(&w, "value");
    } else {
        json_key(&w, "modelId");
    }
    json_write_str(&w, str_from_cstr(value));
    json_end_object(&w);
    a->model_request = rpc_peer_request(
        &a->peer, a->model_way == MODELS_CONFIG ? "session/set_config_option" : "session/set_model",
        (Str){(const char *)params.items, params.len});
    array_free(&params);
    a->model_wanted = index;
    return true;
}

static void read_usage_update(AcpAgent *a, const JsonValue *u) {
    a->usage.context = (u64)MAX(json_int(json_get(u, "used"), 0), 0);
    a->usage.window = (u64)MAX(json_int(json_get(u, "size"), 0), 0);
    const JsonValue *cost = json_get(u, "cost");
    if (cost && cost->type == JSON_OBJECT) {
        a->usage.cost = MAX(json_num(json_get(cost, "amount"), 0), 0);
        copy_field(a->usage.currency, sizeof a->usage.currency, json_get(cost, "currency"));
    }
}

// A draft of the protocol puts the turn's tokens in the prompt's answer.
static void read_turn_usage(AcpAgent *a, const JsonValue *usage) {
    if (!usage || usage->type != JSON_OBJECT) return;
    a->usage.input += (u64)MAX(json_int(json_get(usage, "inputTokens"), 0), 0);
    a->usage.output += (u64)MAX(json_int(json_get(usage, "outputTokens"), 0), 0);
    a->usage.cache_read += (u64)MAX(json_int(json_get(usage, "cachedReadTokens"), 0), 0);
    a->usage.cache_write += (u64)MAX(json_int(json_get(usage, "cachedWriteTokens"), 0), 0);
}

void acp_stats(const AcpAgent *a, AiUsage *out) {
    *out = a->usage;
    bool estimated;
    f64 now = rate_value(&a->meter, 0, &estimated);
    out->streaming = a->state == ACP_WORKING;
    out->rate = out->streaming && now > 0 ? now : a->last_rate;
    out->estimated = true;
    if (!out->output) {
        out->output = (a->chars_done + a->meter.chars + 3) / 4;
        out->output_estimated = out->output > 0;
    }
}

bool acp_prompt(AcpAgent *a, Str text, Str shown) {
    return acp_prompt_with(a, text, shown, NULL, 0);
}

// Nothing is being answered, and nothing is waiting for the session to open.
static bool can_prompt(const AcpAgent *a) {
    return a->state == ACP_READY || (a->state == ACP_STARTING && !a->queued);
}

// The first message waiting becomes the prompt.
static void take_next(AcpAgent *a) {
    Queued q;
    if (!can_prompt(a) || !queue_pop(&a->queue, &q)) return;
    queue_hold(&a->queue, false);
    transcript_add(&a->transcript, NOTE_USER, q.shown.len ? q.shown : q.text);
    char *blocks = prompt_blocks(q.text, q.images, q.image_count);
    queued_free(&q);
    if (a->state == ACP_STARTING) {
        a->queued = blocks; // sent once the session is open
    } else {
        send_prompt(a, blocks);
        free(blocks);
    }
}

bool acp_prompt_with(AcpAgent *a, Str text, Str shown, const AcpImage *images, u32 count) {
    if ((!text.len && !count) || a->state == ACP_FAILED) return false;
    if (count && !acp_takes_images(a)) return false;
    // Behind what waits already: the messages go in the order they were written.
    if (!queue_push(&a->queue, text, shown, images, count)) return false;
    take_next(a);
    return true;
}

MessageQueue *acp_queue(AcpAgent *a) {
    return &a->queue;
}

bool acp_resume(AcpAgent *a) {
    if (!can_prompt(a) || !a->queue.items.len) return false;
    take_next(a);
    return true;
}

bool acp_takes_images(const AcpAgent *a) {
    return !a->images_known || a->takes_images;
}

static Str session_params(AcpAgent *a, Arena *arena) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "sessionId");
    json_write_str(&w, str_from_cstr(a->session));
    json_end_object(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

void acp_answer(AcpAgent *a, const char *option_id) {
    if (!a->question.request || !a->question_id) return;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *id = json_parse(scratch.arena, str_from_cstr(a->question_id), NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "outcome");
    json_begin_object(&w);
    json_key(&w, "outcome");
    json_write_str(&w, option_id ? S("selected") : S("cancelled"));
    if (option_id) {
        json_key(&w, "optionId");
        json_write_str(&w, str_from_cstr(option_id));
    }
    json_end_object(&w);
    json_end_object(&w);
    rpc_peer_respond(&a->peer, id, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    a->question.request = 0;
    free(a->question_id);
    a->question_id = NULL;
    a->transcript.revision++;
}

void acp_cancel(AcpAgent *a) {
    a->go_on = false;
    if (a->state != ACP_WORKING) return;
    // A question left open is answered by the cancelling.
    acp_answer(a, NULL);
    ArenaMark scratch = scratch_begin(NULL);
    rpc_peer_notify(&a->peer, "session/cancel", session_params(a, scratch.arena));
    scratch_end(scratch);
}

bool acp_send_now(AcpAgent *a, u32 index) {
    if (a->state == ACP_FAILED || !queue_move_first(&a->queue, index)) return false;
    if (a->state == ACP_WORKING) {
        // It goes when the agent has answered the cancelling.
        acp_cancel(a);
        a->go_on = true;
    } else {
        take_next(a);
    }
    return true;
}

// --- what the agent asks of Wye -------------------------------------------------------------

static void read_file(AcpAgent *a, const JsonValue *id, const JsonValue *params, Arena *arena) {
    const char *why = "path has to be a string";
    const JsonValue *path = json_get(params, "path");
    char *abs = path && path->type == JSON_STRING
                    ? tool_resolve(a->env->root, path->string, arena, &why)
                    : NULL;
    Str text = S("");
    bool exists;
    if (abs) why = tool_file_text(a->env, abs, arena, &text, &exists);
    if (why) {
        rpc_peer_fail(&a->peer, id, -32602, why);
        return;
    }
    // "line" counts from 1; "limit" is a number of lines.
    i64 line = json_int(json_get(params, "line"), 1),
        limit = json_int(json_get(params, "limit"), 0);
    usize start = 0;
    for (i64 k = 1; k < line && start < text.len; k++) {
        usize nl = str_find_char(str_sub(text, start, text.len), '\n');
        start = nl == STR_NPOS ? text.len : start + nl + 1;
    }
    usize end = limit > 0 ? start : text.len;
    for (i64 k = 0; k < limit && end < text.len; k++) {
        usize nl = str_find_char(str_sub(text, end, text.len), '\n');
        end = nl == STR_NPOS ? text.len : end + nl + 1;
    }
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "content");
    json_write_str(&w, str_sub(text, start, end));
    json_end_object(&w);
    rpc_peer_respond(&a->peer, id, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static void write_file(AcpAgent *a, const JsonValue *id, const JsonValue *params, Arena *arena) {
    const char *why = "path and content have to be strings";
    const JsonValue *path = json_get(params, "path"), *content = json_get(params, "content");
    char *abs = path && path->type == JSON_STRING && content && content->type == JSON_STRING
                    ? tool_resolve(a->env->root, path->string, arena, &why)
                    : NULL;
    if (abs) {
        // As for the built-in agent: a proposal, and never over a file that is not text.
        Str old;
        bool exists;
        why = tool_file_text(a->env, abs, arena, &old, &exists);
        if (!exists) why = NULL;
        if (!why && content->string.len > TOOL_MAX_WRITE)
            why = "that is too much text for one file";
        if (!why) why = a->env->propose(a->env->user, abs, content->string);
    }
    if (why)
        rpc_peer_fail(&a->peer, id, -32602, why);
    else
        rpc_peer_respond(&a->peer, id, S("{}"));
}

static void ask_permission(AcpAgent *a, const JsonValue *id, const JsonValue *params) {
    const JsonValue *options = json_get(params, "options");
    AcpQuestion q = {.request = ++a->questions};
    copy(q.title, sizeof q.title,
         json_str(json_path(params, "toolCall.title"), S("The agent asks for permission")));
    for (u32 i = 0; options && options->type == JSON_ARRAY && i < options->item_count &&
                    q.count < ACP_MAX_OPTIONS;
         i++) {
        Str oid = json_str(json_get(options->items[i], "optionId"), S(""));
        if (!oid.len || oid.len >= sizeof q.options[0].id) continue;
        copy(q.options[q.count].id, sizeof q.options[0].id, oid);
        copy(q.options[q.count].name, sizeof q.options[0].name,
             json_str(json_get(options->items[i], "name"), oid));
        copy(q.options[q.count].kind, sizeof q.options[0].kind,
             json_str(json_get(options->items[i], "kind"), S("")));
        q.count++;
    }
    // One question at a time: a second one while the first is open is refused.
    if (a->question.request || !q.count) {
        rpc_peer_respond(&a->peer, id, S("{\"outcome\":{\"outcome\":\"cancelled\"}}"));
        return;
    }
    ByteBuf raw = {0};
    JsonWriter w = json_writer(&raw);
    json_write_value(&w, id);
    a->question = q;
    free(a->question_id);
    a->question_id = dup_str((Str){(const char *)raw.items, raw.len});
    array_free(&raw);
    a->transcript.revision++;
}

static void on_update(AcpAgent *a, const JsonValue *params) {
    const JsonValue *u = json_get(params, "update");
    Str kind = json_str(json_get(u, "sessionUpdate"), S(""));
    bool message = str_eq(kind, S("agent_message_chunk"));
    if (message || str_eq(kind, S("agent_thought_chunk"))) {
        const JsonValue *content = json_get(u, "content");
        Str text = str_eq(json_str(json_get(content, "type"), S("")), S("text"))
                       ? json_str(json_get(content, "text"), S(""))
                       : S("");
        if (text.len) {
            transcript_append(&a->transcript, message ? NOTE_ASSISTANT : NOTE_THOUGHT, text);
            rate_text(&a->meter, text, os_now_ns());
        }
    } else if (str_eq(kind, S("usage_update"))) {
        read_usage_update(a, u);
        a->transcript.revision++;
    } else if (str_eq(kind, S("config_option_update"))) {
        read_config_options(a, json_get(u, "configOptions"));
    } else if (str_eq(kind, S("current_model_update"))) {
        set_current(&a->models, json_str(json_get(u, "currentModelId"), S("")));
        a->transcript.revision++;
    } else if (str_eq(kind, S("tool_call")) || str_eq(kind, S("tool_call_update"))) {
        Str id = json_str(json_get(u, "toolCallId"), S(""));
        Str title = json_str(json_get(u, "title"), S(""));
        Str status = json_str(json_get(u, "status"), S(""));
        if (!id.len || id.len >= sizeof((Note *)0)->id) return;
        Note *n = transcript_find(&a->transcript, id);
        title = str_sub(title, 0, MIN(MIN(str_find_char(title, '\n'), title.len), 300));
        if (!n) {
            n = transcript_add(&a->transcript, NOTE_TOOL, title.len ? title : S("tool"));
            copy(n->id, sizeof n->id, id);
            n->status = NOTE_RUNNING;
        } else if (title.len) {
            array_clear(&n->text);
            array_append(&n->text, (const u8 *)title.ptr, title.len);
        }
        if (str_eq(status, S("completed"))) n->status = NOTE_DONE;
        if (str_eq(status, S("failed"))) n->status = NOTE_FAILED;
        a->transcript.revision++;
    }
    // Plans, modes and commands are not shown.
}

static void on_response(AcpAgent *a, const JsonValue *msg) {
    i64 id = json_int(json_get(msg, "id"), 0);
    const JsonValue *result = json_get(msg, "result"), *error = json_get(msg, "error");
    char why[240];
    Str said = json_str(json_get(error, "message"), S("no reason given"));
    snprintf(why, sizeof why, "the agent refused: %.*s", (int)MIN(said.len, 180), said.ptr);
    if (id && id == a->init_id) {
        a->init_id = 0;
        if (error || !result) {
            failed(a, why);
            return;
        }
        a->images_known = true;
        a->takes_images = json_bool(
            json_get(json_get(json_get(result, "agentCapabilities"), "promptCapabilities"),
                     "image"),
            false);
        ByteBuf params = {0};
        JsonWriter w = json_writer(&params);
        json_begin_object(&w);
        json_key(&w, "cwd");
        json_write_str(&w, str_from_cstr(a->env->root));
        json_key(&w, "mcpServers");
        json_begin_array(&w);
        json_end_array(&w);
        json_end_object(&w);
        a->session_id = rpc_peer_request(&a->peer, "session/new",
                                         (Str){(const char *)params.items, params.len});
        array_free(&params);
    } else if (id && id == a->session_id) {
        a->session_id = 0;
        Str session = json_str(json_get(result, "sessionId"), S(""));
        if (error || !session.len || session.len >= sizeof a->session) {
            // Most often: the agent wants its own sign-in done first.
            failed(a, error ? why : "the agent opened no session");
            return;
        }
        copy(a->session, sizeof a->session, session);
        a->state = ACP_READY;
        read_config_options(a, json_get(result, "configOptions"));
        read_models_list(a, json_get(result, "models"));
        if (a->queued) {
            send_prompt(a, a->queued);
            free(a->queued);
            a->queued = NULL;
        }
    } else if (id && id == a->option_request) {
        a->option_request = 0;
        if (error) {
            transcript_add(&a->transcript, NOTE_ERROR, str_from_cstr(why));
        } else if (json_get(result, "configOptions")) {
            read_config_options(a, json_get(result, "configOptions"));
        } else if (a->option_wanted >= 0 && (u32)a->option_wanted < a->option_count) {
            a->options[a->option_wanted].choices.current = a->option_value;
        }
        a->option_wanted = -1;
        a->transcript.revision++;
    } else if (id && id == a->model_request) {
        a->model_request = 0;
        if (error) {
            transcript_add(&a->transcript, NOTE_ERROR, str_from_cstr(why));
        } else if (json_get(result, "configOptions")) {
            read_config_options(a, json_get(result, "configOptions"));
        } else if (a->model_wanted >= 0) {
            a->models.current = a->model_wanted;
        }
        a->model_wanted = -1;
        a->transcript.revision++;
    } else if (id && id == a->prompt_id) {
        a->prompt_id = 0;
        a->state = ACP_READY;
        read_turn_usage(a, json_get(result, "usage"));
        bool estimated;
        f64 rate = rate_value(&a->meter, 0, &estimated);
        if (rate > 0) a->last_rate = rate;
        a->chars_done += a->meter.chars;
        a->meter = (RateMeter){0};
        acp_answer(a, NULL);
        Str reason = json_str(json_get(result, "stopReason"), S(""));
        for (usize i = 0; i < a->transcript.notes.len; i++)
            if (a->transcript.notes.items[i].status == NOTE_RUNNING)
                a->transcript.notes.items[i].status = NOTE_DONE;
        usize notes = a->transcript.notes.len;
        if (error)
            transcript_add(&a->transcript, NOTE_ERROR, str_from_cstr(why));
        else if (str_eq(reason, S("cancelled")))
            transcript_add(&a->transcript, NOTE_INFO, S("Stopped."));
        else if (str_eq(reason, S("refusal")))
            transcript_add(&a->transcript, NOTE_ERROR, S("The agent declined this request."));
        else if (str_eq(reason, S("max_tokens")) || str_eq(reason, S("max_turn_requests")))
            transcript_add(&a->transcript, NOTE_ERROR,
                           S("The agent stopped at one of its limits."));
        a->transcript.revision++;
        // The next message waiting goes, unless the turn went wrong or was
        // stopped, and then the person decides.
        if (a->go_on || a->transcript.notes.len == notes)
            take_next(a);
        else
            queue_hold(&a->queue, true);
        a->go_on = false;
    }
}

void acp_poll(AcpAgent *a) {
    if (a->state == ACP_FAILED) return;
    for (;;) {
        ArenaMark scratch = scratch_begin(NULL);
        const JsonValue *msg = NULL;
        int r = rpc_peer_next(&a->peer, scratch.arena, &msg);
        if (r > 0) {
            const JsonValue *id = json_get(msg, "id"), *params = json_get(msg, "params");
            Str method = json_str(json_get(msg, "method"), S(""));
            if (!json_get(msg, "method")) {
                on_response(a, msg);
            } else if (str_eq(method, S("session/update"))) {
                on_update(a, params);
            } else if (!id) {
                // Other notifications mean nothing here.
            } else if (str_eq(method, S("fs/read_text_file"))) {
                read_file(a, id, params, scratch.arena);
            } else if (str_eq(method, S("fs/write_text_file"))) {
                write_file(a, id, params, scratch.arena);
            } else if (str_eq(method, S("session/request_permission"))) {
                ask_permission(a, id, params);
            } else {
                rpc_peer_fail(&a->peer, id, -32601, "not supported");
            }
        } else if (r < 0) {
            failed(a, "the agent's program stopped");
        }
        scratch_end(scratch);
        if (r <= 0 || a->state == ACP_FAILED) break;
    }
    if (a->state == ACP_STARTING && os_now_ns() - a->started_ns > START_TIMEOUT_NS)
        failed(a, "the agent did not answer");
}

AcpState acp_state(const AcpAgent *a) {
    return a->state;
}

const char *acp_error(const AcpAgent *a) {
    return a->error;
}

Transcript *acp_transcript(AcpAgent *a) {
    return &a->transcript;
}

const AcpQuestion *acp_question(const AcpAgent *a) {
    return &a->question;
}
