#include "ai/acp.h"
#include "base/base64.h"
#include "base/sha256.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/diff.h"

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
    char image_dir[512]; // where the pictures it shows are written; empty when there is none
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
    const char *tmp = getenv("TMPDIR");
    snprintf(a->image_dir, sizeof a->image_dir, "%s/wye-agent-images",
             tmp && tmp[0] ? tmp : "/tmp");
    if (!os_make_dir(a->image_dir)) a->image_dir[0] = 0;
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

// --- what the agent shows, as Markdown ----------------------------------------------------------

#define IMAGE_BYTES_MAX (20u << 20) // a picture bigger than this is not kept
#define TOOL_LINES_MAX 20           // lines of a tool's output shown under its call
#define DIFF_LINES_MAX 60           // lines of one diff
#define DIFF_CONTEXT 2              // unchanged lines around each change

// A link's text: one line, without the brackets that would end it.
static Str link_label(Arena *arena, Str s) {
    char *out = arena_push(arena, s.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (n >= 200 && utf8_is_boundary((u8)c)) break;
        if (c == '[' || c == ']') continue;
        out[n++] = c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
    }
    return (Str){out, n};
}

// A destination between angle brackets, which allows spaces; one that would
// break out of them is not linked.
static bool linkable(Str uri) {
    if (!uri.len || uri.len > 2000) return false;
    for (usize i = 0; i < uri.len; i++)
        if (uri.ptr[i] == '<' || uri.ptr[i] == '>' || uri.ptr[i] == '\n' || uri.ptr[i] == '\r')
            return false;
    return true;
}

static Str link_to(Arena *arena, Str label, Str uri) {
    label = link_label(arena, label);
    if (!linkable(uri)) return label;
    return str_fmt(arena, "[%.*s](<%.*s>)", STR_ARG(label.len ? label : uri), STR_ARG(uri));
}

static Str base_name(Str path) {
    while (path.len > 1 && path.ptr[path.len - 1] == '/') path.len--;
    usize at = path.len;
    while (at > 0 && path.ptr[at - 1] != '/') at--;
    return str_sub(path, at, path.len);
}

// The language of a fence, from a name's extension: "a/b.py" -> "py".
static Str fence_language(Str uri) {
    Str name = base_name(uri);
    usize dot = name.len;
    while (dot > 0 && name.ptr[dot - 1] != '.') dot--;
    if (!dot || dot == name.len || name.len - dot > 12) return S("");
    Str ext = str_sub(name, dot, name.len);
    for (usize i = 0; i < ext.len; i++) {
        char c = ext.ptr[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return S("");
    }
    return ext;
}

// Backticks enough to open a fence that the text cannot close.
static Str fence_for(Arena *arena, Str text) {
    usize longest = 0, run = 0;
    for (usize i = 0; i < text.len; i++) {
        run = text.ptr[i] == '`' ? run + 1 : 0;
        longest = MAX(longest, run);
    }
    usize n = MAX(longest + 1, 3);
    char *out = arena_push(arena, n, 1);
    memset(out, '`', n);
    return (Str){out, n};
}

static Str fenced(Arena *arena, Str text, Str language) {
    Str fence = fence_for(arena, text);
    bool nl = text.len && text.ptr[text.len - 1] == '\n';
    return str_fmt(arena, "%.*s%.*s\n%.*s%s%.*s", STR_ARG(fence), STR_ARG(language), STR_ARG(text),
                   nl || !text.len ? "" : "\n", STR_ARG(fence));
}

// The bytes of a picture, written where they can be drawn from; the path, or
// empty when they are not a picture of a kind that is drawn.
static Str keep_image(Arena *arena, Str mime, Str data, const char *dir) {
    static const struct {
        const char *mime, *ext;
    } kinds[] = {{"image/png", "png"},
                 {"image/jpeg", "jpg"},
                 {"image/jpg", "jpg"},
                 {"image/gif", "gif"},
                 {"image/webp", "webp"}};
    const char *ext = NULL;
    for (usize i = 0; i < ARRAY_LEN(kinds); i++)
        if (str_eq(mime, str_from_cstr(kinds[i].mime))) ext = kinds[i].ext;
    Str bytes;
    if (!dir || !ext || data.len > IMAGE_BYTES_MAX / 3 * 4 + 4 ||
        !base64_decode(arena, data, &bytes) || !bytes.len)
        return S("");
    Sha256 sha;
    sha256_init(&sha);
    sha256_update(&sha, bytes.ptr, bytes.len);
    char hex[65];
    sha256_finish(&sha, hex);
    hex[24] = 0;
    char *path = str_cstr(arena, str_fmt(arena, "%s/%s.%s", dir, hex, ext));
    if (!os_file_info(path).exists && !os_write_file(path, bytes)) return S("");
    return str_from_cstr(path);
}

Str acp_block_markdown(Arena *arena, const JsonValue *block, const char *image_dir) {
    Str type = json_str(json_get(block, "type"), S(""));
    if (str_eq(type, S("text"))) return json_str(json_get(block, "text"), S(""));
    if (str_eq(type, S("image"))) {
        Str path = keep_image(arena, json_str(json_get(block, "mimeType"), S("")),
                              json_str(json_get(block, "data"), S("")), image_dir);
        Str uri = path.len ? path : json_str(json_get(block, "uri"), S(""));
        if (!linkable(uri)) return S("\n\n*[image]*\n\n");
        return str_fmt(arena, "\n\n![image](<%.*s>)\n\n", STR_ARG(uri));
    }
    if (str_eq(type, S("audio"))) {
        Str mime = link_label(arena, json_str(json_get(block, "mimeType"), S("")));
        return str_fmt(arena, "\n\n*[%.*s%saudio]*\n\n", STR_ARG(mime), mime.len ? " " : "");
    }
    if (str_eq(type, S("resource_link"))) {
        Str uri = json_str(json_get(block, "uri"), S(""));
        Str label = json_str(json_get(block, "title"), json_str(json_get(block, "name"), S("")));
        return str_fmt(arena, "\n\n%.*s\n\n", STR_ARG(link_to(arena, label, uri)));
    }
    if (str_eq(type, S("resource"))) {
        const JsonValue *r = json_get(block, "resource");
        Str uri = json_str(json_get(r, "uri"), S(""));
        Str link = link_to(arena, base_name(uri), uri);
        const JsonValue *text = json_get(r, "text");
        if (!text || text->type != JSON_STRING)
            return str_fmt(arena, "\n\n%.*s\n\n", STR_ARG(link));
        return str_fmt(arena, "\n\n%.*s\n\n%.*s\n\n", STR_ARG(link),
                       STR_ARG(fenced(arena, text->string, fence_language(uri))));
    }
    return S("");
}

// The first TOOL_LINES_MAX lines; a fence left open by the cut is closed.
static Str cut_output(Arena *arena, Str text) {
    usize at = 0, lines = 0;
    while (at < text.len && lines < TOOL_LINES_MAX) {
        usize eol = at;
        while (eol < text.len && text.ptr[eol] != '\n') eol++;
        at = eol + 1;
        lines++;
    }
    if (at >= text.len) return text;
    u32 more = 0;
    for (usize i = at; i < text.len; i++) more += text.ptr[i] == '\n';
    if (text.ptr[text.len - 1] != '\n') more++;
    Str kept = str_sub(text, 0, at);
    // An open fence is a line that starts with three backticks, an odd number of times.
    Str fence = S("");
    for (usize p = 0; p < kept.len;) {
        usize eol = p;
        while (eol < kept.len && kept.ptr[eol] != '\n') eol++;
        Str line = str_sub(kept, p, eol);
        usize ticks = 0;
        while (ticks < line.len && line.ptr[ticks] == '`') ticks++;
        if (ticks >= 3) {
            if (!fence.len)
                fence = str_sub(line, 0, ticks);
            else if (ticks >= fence.len && ticks == line.len)
                fence = S("");
        }
        p = eol + 1;
    }
    return str_fmt(arena, "%.*s%.*s%s\n*%u more line%s*", STR_ARG(kept), STR_ARG(fence),
                   fence.len ? "\n" : "", more, more == 1 ? "" : "s");
}

static Str line_at(Str text, const usize *starts, u32 k) {
    Str line = str_sub(text, starts[k], starts[k + 1]);
    if (line.len && line.ptr[line.len - 1] == '\n') line.len--;
    return line;
}

// Where each line starts, and one past the end.
static usize *line_starts(Arena *arena, Str text, u32 *count) {
    u32 n = 0;
    for (usize i = 0; i < text.len; i++) n += text.ptr[i] == '\n';
    if (text.len && text.ptr[text.len - 1] != '\n') n++;
    usize *starts = arena_alloc_n(arena, usize, n + 1);
    u32 k = 0;
    starts[0] = 0;
    for (usize i = 0; i < text.len; i++)
        if (text.ptr[i] == '\n' && k < n) starts[++k] = i + 1;
    starts[n] = text.len;
    *count = n;
    return starts;
}

// A diff of the two texts, each change with a little of what is around it.
static Str diff_markdown(Arena *arena, Str path, Str old_text, Str new_text) {
    DiffHunks hunks = {0};
    diff_lines(old_text, new_text, &hunks);
    u32 old_n, new_n;
    usize *olds = line_starts(arena, old_text, &old_n);
    usize *news = line_starts(arena, new_text, &new_n);
    ByteBuf out = {0};
    u32 shown = 0, hidden = 0;
    u32 next_old = 0; // old lines before this one are written already
    for (usize h = 0; h < hunks.len; h++) {
        const DiffHunk *d = &hunks.items[h];
        u32 from = d->old_start > DIFF_CONTEXT ? d->old_start - DIFF_CONTEXT : 0;
        if (h && from > next_old) {
            array_append(&out, (const u8 *)"\xe2\x8b\xaf\n", 4); // ⋯
        }
        from = MAX(from, next_old);
        // Context before: old and new agree there, so the old lines will do.
        for (u32 k = from; k < d->old_start; k++) {
            Str l = line_at(old_text, olds, k);
            if (shown++ < DIFF_LINES_MAX) {
                array_push(&out, ' ');
                array_append(&out, (const u8 *)l.ptr, l.len);
                array_push(&out, '\n');
            } else {
                hidden++;
            }
        }
        for (u32 k = d->old_start; k < d->old_start + d->old_count && k < old_n; k++) {
            Str l = line_at(old_text, olds, k);
            if (shown++ < DIFF_LINES_MAX) {
                array_push(&out, '-');
                array_append(&out, (const u8 *)l.ptr, l.len);
                array_push(&out, '\n');
            } else {
                hidden++;
            }
        }
        for (u32 k = d->new_start; k < d->new_start + d->new_count && k < new_n; k++) {
            Str l = line_at(new_text, news, k);
            if (shown++ < DIFF_LINES_MAX) {
                array_push(&out, '+');
                array_append(&out, (const u8 *)l.ptr, l.len);
                array_push(&out, '\n');
            } else {
                hidden++;
            }
        }
        next_old = d->old_start + d->old_count;
        // Context after, up to the next change's own context.
        u32 until = MIN(next_old + DIFF_CONTEXT, old_n);
        if (h + 1 < hunks.len) until = MIN(until, hunks.items[h + 1].old_start);
        for (u32 k = next_old; k < until; k++) {
            Str l = line_at(old_text, olds, k);
            if (shown++ < DIFF_LINES_MAX) {
                array_push(&out, ' ');
                array_append(&out, (const u8 *)l.ptr, l.len);
                array_push(&out, '\n');
            } else {
                hidden++;
            }
        }
        next_old = until;
    }
    array_free(&hunks);
    Str body = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    Str uri = path.len && path.ptr[0] == '/' ? str_fmt(arena, "file://%.*s", STR_ARG(path)) : path;
    Str diff = body.len ? fenced(arena, body, S("diff")) : S("*no change*");
    Str result = str_fmt(arena, "%.*s\n\n%.*s", STR_ARG(link_to(arena, base_name(path), uri)),
                         STR_ARG(diff));
    if (hidden)
        result = str_fmt(arena, "%.*s\n\n*%u more line%s*", STR_ARG(result), hidden,
                         hidden == 1 ? "" : "s");
    return result;
}

Str acp_tool_markdown(Arena *arena, const JsonValue *content, const char *image_dir) {
    if (!content || content->type != JSON_ARRAY) return S("");
    Str out = S("");
    for (u32 i = 0; i < content->item_count && i < 64; i++) {
        const JsonValue *item = content->items[i];
        Str type = json_str(json_get(item, "type"), S("")), part = S("");
        if (str_eq(type, S("content"))) {
            const JsonValue *block = json_get(item, "content");
            part = acp_block_markdown(arena, block, image_dir);
            if (str_eq(json_str(json_get(block, "type"), S("")), S("text")))
                part = cut_output(arena, part);
        } else if (str_eq(type, S("diff"))) {
            part = diff_markdown(arena, json_str(json_get(item, "path"), S("")),
                                 json_str(json_get(item, "oldText"), S("")),
                                 json_str(json_get(item, "newText"), S("")));
        }
        // A terminal is not shown: Wye lends none.
        part = str_trim(part);
        if (!part.len) continue;
        out = out.len ? str_fmt(arena, "%.*s\n\n%.*s", STR_ARG(out), STR_ARG(part)) : part;
    }
    return out;
}

static void on_update(AcpAgent *a, const JsonValue *params) {
    const JsonValue *u = json_get(params, "update");
    Str kind = json_str(json_get(u, "sessionUpdate"), S(""));
    bool message = str_eq(kind, S("agent_message_chunk"));
    if (message || str_eq(kind, S("agent_thought_chunk"))) {
        ArenaMark scratch = scratch_begin(NULL);
        Str text = acp_block_markdown(scratch.arena, json_get(u, "content"),
                                      a->image_dir[0] ? a->image_dir : NULL);
        if (text.len) {
            transcript_append(&a->transcript, message ? NOTE_ASSISTANT : NOTE_THOUGHT, text);
            rate_text(&a->meter, text, os_now_ns());
        }
        scratch_end(scratch);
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
        // The protocol sends the whole content again each time it changes.
        const JsonValue *content = json_get(u, "content");
        if (content && content->type == JSON_ARRAY) {
            ArenaMark scratch = scratch_begin(NULL);
            Str detail =
                acp_tool_markdown(scratch.arena, content, a->image_dir[0] ? a->image_dir : NULL);
            array_clear(&n->detail);
            array_append(&n->detail, (const u8 *)detail.ptr, detail.len);
            scratch_end(scratch);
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
