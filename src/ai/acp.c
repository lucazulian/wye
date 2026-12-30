#include "ai/acp.h"
#include "ai/command_rules.h"
#include "platform/command.h"
#include "base/base64.h"
#include "base/sha256.h"
#include "base/utf8.h"
#include "language/lsp.h"
#include "platform/os.h"
#include "text/diff.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define START_TIMEOUT_NS 60000000000ull

// A command the agent runs through Wye (terminal/create), until it releases it.
typedef struct AcpTerminal {
    char id[24];
    Command *command;
    char *waiting; // the JSON id of a terminal/wait_for_exit still to be answered
    char note[80]; // the tool call that shows it, when the agent said so
    usize shown;   // the output length the note shows
} AcpTerminal;

// terminal/create waiting for the person's yes, in ask mode.
typedef struct AcpPendingRun {
    char *request; // the JSON id to answer
    char *line;    // the shell command line
    char *cwd;
    char **env;
    usize output_max;
} AcpPendingRun;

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
    char load[256];     // a session of an earlier run to load; empty for a new one
    Transcript history; // shown when it cannot be loaded
    bool can_load;      // agentCapabilities.loadSession
    i64 init_id, session_id, prompt_id, load_id;
    u64 started_ns;
    char *queued, *queued_shown; // said before the session was open: the prompt, as JSON
    MessageQueue queue;          // said while a prompt was being answered
    bool go_on;                  // the turn was cancelled to send the next message at once
    // A message was sent while an earlier session was being loaded: it waits in the queue,
    // and goes once the agent has told the conversation again, so it comes after it.
    bool after_load;
    // promptCapabilities, once initialize answered: images, audio, and files embedded as
    // resources ("embeddedContext").
    bool images_known, takes_images, takes_audio, takes_context;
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
    AcpTerminal terminals[ACP_MAX_TERMINALS];
    u32 terminal_count;
    u64 terminals_made;
    AcpPendingRun run; // asked of the person; request NULL when nothing is
    bool run_question; // the question shown is the run's, not the agent's
    usize plan_note;   // 1 + the note that shows the turn's plan; 0 for none
    // Signing in: the ways the agent offers, each with the command line a terminal runs for
    // it when it has one, and where the person's choice has got to.
    struct {
        char id[64], name[80], label[80];
        char *line;
    } auth[ACP_MAX_AUTH];
    u32 auth_count;
    bool needs_auth;    // refused for want of a sign-in
    bool auth_question; // the question shown asks how to sign in
    i64 auth_id;        // the "authenticate" request under way
    i32 login;          // the way chosen whose command waits to be taken; -1 for none
    bool login_running; // taken: its terminal has not ended yet
    void (*wake)(void *user);
    void *user;
};

// The JSON-RPC code the protocol gives a request refused for want of a sign-in.
#define AUTH_REQUIRED (-32000)
// What tells an agent that a sign-in it names as a command can be run here, in a terminal.
#define AUTH_CAPABILITY "\"_meta\":{\"terminal-auth\":true}"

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
    a->wake = wake;
    a->user = user;
    a->started_ns = os_now_ns();
    a->login = -1;
    a->models.current = -1;
    a->model_wanted = -1;
    const char *tmp = getenv("TMPDIR");
    // Pictures of a conversation: in a folder of this user alone, also under a shared /tmp.
    snprintf(a->image_dir, sizeof a->image_dir, "%s/wye-agent-images-%u",
             tmp && tmp[0] ? tmp : "/tmp", (unsigned)getuid());
    if (!os_private_dir(a->image_dir, true)) a->image_dir[0] = 0;
    if (!argv || !argv[0] ||
        !rpc_peer_start(&a->peer, argv, env_vars, env->root, log, wake, user)) {
        failed(a, "the agent's program cannot be started");
        return a;
    }
    os_child_named(ai_process_pid(a->peer.process), name); // "Claude Agent", not "node"
    // Wye lends its files, and terminals in a folder the person trusted.
    a->init_id = rpc_peer_request(
        &a->peer, "initialize",
        env->commands
            ? S("{\"protocolVersion\":1,\"clientCapabilities\":{\"fs\":{\"readTextFile\":true,"
                "\"writeTextFile\":true},\"terminal\":true," AUTH_CAPABILITY "},"
                "\"clientInfo\":{\"name\":\"wye\",\"title\":\"Wye\",\"version\":\"0.9\"}}")
            : S("{\"protocolVersion\":1,\"clientCapabilities\":{\"fs\":{\"readTextFile\":true,"
                "\"writeTextFile\":true},\"terminal\":false," AUTH_CAPABILITY "},"
                "\"clientInfo\":{\"name\":\"wye\",\"title\":\"Wye\",\"version\":\"0.9\"}}"));
    return a;
}

static void run_free(AcpPendingRun *r) {
    free(r->request);
    free(r->line);
    free(r->cwd);
    for (char **e = r->env; e && *e; e++) free(*e);
    free(r->env);
    *r = (AcpPendingRun){0};
}

void acp_stop(AcpAgent *a) {
    if (!a) return;
    for (u32 i = 0; i < a->terminal_count; i++) {
        command_free(a->terminals[i].command);
        free(a->terminals[i].waiting);
    }
    run_free(&a->run);
    rpc_peer_stop(&a->peer);
    transcript_clear(&a->transcript);
    transcript_clear(&a->history);
    queue_clear(&a->queue);
    free(a->queued);
    free(a->queued_shown);
    free(a->question_id);
    for (u32 i = 0; i < a->auth_count; i++) free(a->auth[i].line);
    free(a);
}

void acp_restore(AcpAgent *a, const char *session, Transcript *history, MessageQueue *queue) {
    snprintf(a->load, sizeof a->load, "%s", session ? session : "");
    transcript_clear(&a->history);
    a->history = *history;
    *history = (Transcript){0};
    queue_clear(&a->queue);
    a->queue = *queue;
    *queue = (MessageQueue){0};
    queue_hold(&a->queue, true);
    a->queue.revision++;
    if (a->state == ACP_FAILED) {
        // Nothing will be loaded: what there was is shown above the reason.
        Transcript said = a->transcript;
        a->transcript = a->history;
        a->history = (Transcript){0};
        for (usize i = 0; i < said.notes.len; i++)
            array_push(&a->transcript.notes, said.notes.items[i]);
        array_free(&said.notes);
        a->transcript.revision++;
    }
}

const char *acp_session(const AcpAgent *a) {
    return a->session;
}

// The conversation kept from before goes into the transcript, ahead of what the new session says.
static void show_history(AcpAgent *a, const char *why) {
    if (!a->history.notes.len) return;
    Transcript now = a->transcript;
    a->transcript = a->history;
    a->history = (Transcript){0};
    for (usize i = 0; i < now.notes.len; i++) array_push(&a->transcript.notes, now.notes.items[i]);
    array_free(&now.notes);
    transcript_add(&a->transcript, NOTE_INFO, str_from_cstr(why));
}

// The address an embedded file is given: its path as a file URI, else its name.
static Str file_uri(Arena *arena, const char *name) {
    Str n = str_from_cstr(name ? name : "");
    if (n.len && n.ptr[0] == '/') return lsp_path_to_uri(arena, n);
    return str_fmt(arena, "attachment:%.*s", STR_ARG(n.len ? n : S("file")));
}

// The prompt's content blocks, as a JSON array: the files, then the text. An image goes as an
// image, a sound as audio where the agent takes it, anything else as a resource with its bytes.
static char *prompt_blocks(const AcpAgent *a, Str text, const AcpFile *files, u32 count) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    ArenaMark scratch = scratch_begin(NULL);
    json_begin_array(&w);
    for (u32 i = 0; i < count; i++) {
        const char *mime = files[i].mime;
        bool image = ai_mime_is_image(mime);
        bool audio = !image && a->takes_audio && !strncmp(mime, "audio/", 6);
        json_begin_object(&w);
        json_key(&w, "type");
        if (image || audio) {
            json_write_str(&w, image ? S("image") : S("audio"));
            json_key(&w, "mimeType");
            json_write_str(&w, str_from_cstr(mime));
            json_key(&w, "data");
            json_write_str(&w, files[i].data);
        } else {
            json_write_str(&w, S("resource"));
            json_key(&w, "resource");
            json_begin_object(&w);
            json_key(&w, "uri");
            json_write_str(&w, file_uri(scratch.arena, files[i].name));
            json_key(&w, "mimeType");
            json_write_str(&w, str_from_cstr(mime));
            json_key(&w, "blob");
            json_write_str(&w, files[i].data);
            json_end_object(&w);
        }
        json_end_object(&w);
    }
    scratch_end(scratch);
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
        read_choices(o, &a->models);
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

bool acp_changing(const AcpAgent *a) {
    return a->state != ACP_FAILED && (a->model_request != 0 || a->option_request != 0);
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
    if (!can_prompt(a) || !a->queue.items.len) return;
    if (a->state == ACP_STARTING && a->load[0]) { // mutate: ignore (ids are long: load[1])
        // What the loaded session tells again would come after the message, and into it.
        a->after_load = true;
        return;
    }
    if (!queue_pop(&a->queue, &q)) return;
    queue_hold(&a->queue, false);
    transcript_add(&a->transcript, NOTE_USER, q.shown.len ? q.shown : q.text);
    a->plan_note = 0; // a new turn, a new plan
    char *blocks = prompt_blocks(a, q.text, q.files, q.file_count);
    queued_free(&q);
    if (a->state == ACP_STARTING) {
        a->queued = blocks; // sent once the session is open
    } else {
        send_prompt(a, blocks);
        free(blocks);
    }
}

static bool auth_ask(AcpAgent *a);

bool acp_prompt_with(AcpAgent *a, Str text, Str shown, const AcpFile *files, u32 count) {
    if ((!text.len && !count) || a->state == ACP_FAILED) return false;
    for (u32 i = 0; i < count; i++)
        if (!acp_takes_file(a, files[i].mime)) return false;
    // Behind what waits already: the messages go in the order they were written.
    if (!queue_push(&a->queue, text, shown, files, count)) return false;
    take_next(a);
    // Said to an agent that still waits for a sign-in: the question that was put away is back.
    if (a->needs_auth && !acp_auth_busy(a)) auth_ask(a);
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

bool acp_takes_file(const AcpAgent *a, const char *mime) {
    if (!a->images_known) return true;
    if (ai_mime_is_image(mime)) return a->takes_images;
    if (!strncmp(mime, "audio/", 6) && a->takes_audio) return true;
    return a->takes_context;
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

static void run_answered(AcpAgent *a, bool allow);

// --- signing in ----------------------------------------------------------------------------------

static bool plain_text(Str s) {
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7f) return false;
    return true;
}

Str acp_login_line(Arena *arena, const JsonValue *method) {
    const JsonValue *term = json_get(json_get(method, "_meta"), "terminal-auth");
    Str command = json_str(json_get(term, "command"), S(""));
    const JsonValue *args = json_get(term, "args");
    u32 count = args && args->type == JSON_ARRAY ? args->item_count : 0;
    if (!command.len || !plain_text(command) || command.len >= 4096 || count > 64) return S("");
    ByteBuf line = {0};
    for (u32 k = 0; k <= count; k++) {
        const JsonValue *item = k ? args->items[k - 1] : NULL;
        Str word = k ? json_str(item, S("")) : command;
        if ((k && item->type != JSON_STRING) || !plain_text(word) || word.len >= 4096) {
            array_free(&line);
            return S("");
        }
        // In single quotes, so that the terminal's shell reads the word as it is.
        if (k) array_push(&line, ' ');
        array_push(&line, '\'');
        for (usize i = 0; i < word.len; i++) {
            if (word.ptr[i] == '\'')
                array_append(&line, "'\\''", 4);
            else
                array_push(&line, (u8)word.ptr[i]);
        }
        array_push(&line, '\'');
    }
    Str out = str_dup(arena, (Str){(const char *)line.items, line.len});
    array_free(&line);
    return out;
}

// The ways of signing in of the agent's first answer. One with a command for a terminal
// keeps its line; a way whose words are not text to show a person is left out, and so is
// one whose command cannot be run as it is written.
static void read_auth_methods(AcpAgent *a, const JsonValue *methods) {
    if (!methods || methods->type != JSON_ARRAY) return;
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < methods->item_count && a->auth_count < ACP_MAX_AUTH; i++) {
        const JsonValue *m = methods->items[i];
        Str id = json_str(json_get(m, "id"), S("")), name = json_str(json_get(m, "name"), id);
        const JsonValue *term = json_get(json_get(m, "_meta"), "terminal-auth");
        Str label = json_str(json_get(term, "label"), name);
        Str line = acp_login_line(scratch.arena, m);
        if (!id.len || id.len >= sizeof a->auth[0].id || !plain_text(id) || !name.len ||
            !plain_text(name) || !plain_text(label) || (term && !line.len))
            continue;
        u32 at = a->auth_count++;
        copy(a->auth[at].id, sizeof a->auth[at].id, id);
        copy(a->auth[at].name, sizeof a->auth[at].name, name);
        copy(a->auth[at].label, sizeof a->auth[at].label, label.len ? label : name);
        if (line.len) a->auth[at].line = dup_str(line);
    }
    scratch_end(scratch);
}

// The question that asks how to sign in. False when something else is being asked.
static bool auth_ask(AcpAgent *a) {
    if (a->question.request || a->run.request || !a->auth_count) return false;
    AcpQuestion q = {.request = ++a->questions, .count = MIN(a->auth_count, ACP_MAX_OPTIONS)};
    snprintf(q.title, sizeof q.title, "Sign in with");
    for (u32 i = 0; i < q.count; i++) {
        snprintf(q.options[i].id, sizeof q.options[i].id, "%s", a->auth[i].id);
        snprintf(q.options[i].name, sizeof q.options[i].name, "%s", a->auth[i].name);
    }
    a->question = q;
    a->auth_question = true;
    a->transcript.revision++;
    return true;
}

// The agent refused a request with "authentication required".
static void auth_needed(AcpAgent *a, Str said) {
    a->needs_auth = true;
    ArenaMark scratch = scratch_begin(NULL);
    transcript_add(&a->transcript, NOTE_ERROR,
                   a->auth_count
                       ? str_fmt(scratch.arena, "Authentication required: %.*s",
                                 (int)MIN(said.len, 160), said.ptr)
                       : str_fmt(scratch.arena,
                                 "Authentication required: %.*s. This agent names no way of "
                                 "signing in from here: sign in with its own program, then "
                                 "start a new thread.",
                                 (int)MIN(said.len, 160), said.ptr));
    scratch_end(scratch);
    auth_ask(a);
}

static void open_session(AcpAgent *a, bool load);

// Signed in: the session that was refused is opened; one that is open goes on.
static void auth_finished(AcpAgent *a) {
    a->needs_auth = false;
    transcript_add(&a->transcript, NOTE_INFO, S("Signed in."));
    if (!a->session[0] && !a->session_id && !a->load_id && a->state != ACP_FAILED)
        open_session(a, a->load[0] && a->can_load);
}

static void auth_chosen(AcpAgent *a, const char *id) {
    for (u32 i = 0; i < a->auth_count; i++) {
        if (strcmp(a->auth[i].id, id)) continue;
        if (a->auth[i].line) {
            a->login = (i32)i; // the application runs it
            return;
        }
        ByteBuf params = {0};
        JsonWriter w = json_writer(&params);
        json_begin_object(&w);
        json_key(&w, "methodId");
        json_write_str(&w, str_from_cstr(id));
        json_end_object(&w);
        a->auth_id = rpc_peer_request(&a->peer, "authenticate",
                                      (Str){(const char *)params.items, params.len});
        array_free(&params);
        return;
    }
}

bool acp_needs_auth(const AcpAgent *a) {
    return a->needs_auth;
}

bool acp_auth_busy(const AcpAgent *a) {
    return a->auth_id || a->login >= 0 || a->login_running;
}

u32 acp_auth_count(const AcpAgent *a) {
    return a->auth_count;
}

bool acp_ask_auth(AcpAgent *a) {
    return a->state != ACP_FAILED && !acp_auth_busy(a) && auth_ask(a);
}

bool acp_login_take(AcpAgent *a, Arena *arena, Str *command, Str *label) {
    if (a->login < 0 || (u32)a->login >= a->auth_count) return false;
    u32 at = (u32)a->login;
    a->login = -1;
    a->login_running = true;
    *command = str_dup(arena, str_from_cstr(a->auth[at].line));
    *label = str_dup(arena, str_from_cstr(a->auth[at].label));
    return true;
}

void acp_login_done(AcpAgent *a, bool ok) {
    if (!a->login_running) return;
    a->login_running = false;
    if (ok) {
        auth_finished(a);
    } else {
        transcript_add(&a->transcript, NOTE_ERROR, S("The sign-in did not finish."));
        auth_ask(a);
    }
    a->transcript.revision++;
}

void acp_answer(AcpAgent *a, const char *option_id) {
    if (a->auth_question) {
        a->auth_question = false;
        a->question.request = 0;
        a->transcript.revision++;
        if (option_id) auth_chosen(a, option_id);
        return;
    }
    if (a->run_question) {
        // Wye's own question, about a command the agent wants to run.
        a->run_question = false;
        a->question.request = 0;
        run_answered(a, option_id &&
                            (!strcmp(option_id, "wye-run") || !strcmp(option_id, "wye-always")));
        a->transcript.revision++;
        return;
    }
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
    if (abs) why = tool_read_text(a->env, abs, arena, &text, &exists);
    if (why) {
        rpc_peer_fail(&a->peer, id, -32602, why);
        return;
    }
    // "line" counts from 1; "limit" is a number of lines.
    i64 line = json_int(json_get(params, "line"), 1),
        limit = json_int(json_get(params, "limit"), 0);
    u32 at = (u32)CLAMP(line, 1, (i64)UINT32_MAX); // mutate: ignore: 0 is the first line too
    if (a->env->visit)
        a->env->visit(a->env->user, abs, at, (u32)CLAMP(limit, 0, (i64)UINT32_MAX),
                      TOOL_VISIT_READ);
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

// --- terminals --------------------------------------------------------------------------------

static Str fenced(Arena *arena, Str text, Str language);

static void respond_to(AcpAgent *a, const char *raw_id, Str result) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *id = json_parse(scratch.arena, str_from_cstr(raw_id), NULL);
    if (id) rpc_peer_respond(&a->peer, id, result);
    scratch_end(scratch);
}

static void fail_to(AcpAgent *a, const char *raw_id, const char *why) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *id = json_parse(scratch.arena, str_from_cstr(raw_id), NULL);
    if (id) rpc_peer_fail(&a->peer, id, -32000, why);
    scratch_end(scratch);
}

static char *raw_of(const JsonValue *v) {
    ByteBuf raw = {0};
    JsonWriter w = json_writer(&raw);
    json_write_value(&w, v);
    array_push(&raw, 0);
    return (char *)raw.items;
}

// Why the agent may not run commands now, or NULL.
static const char *commands_refused(const AcpAgent *a) {
    if (!a->env->commands)
        return "Wye runs no commands here: the person has not trusted this folder";
    if (a->env->mode == TOOL_MODE_PLAN) return "Wye runs no commands in plan mode";
    return NULL;
}

static AcpTerminal *terminal_by_id(AcpAgent *a, const JsonValue *params) {
    Str id = json_str(json_get(params, "terminalId"), S(""));
    for (u32 i = 0; i < a->terminal_count; i++)
        if (str_eq(id, str_from_cstr(a->terminals[i].id))) return &a->terminals[i];
    return NULL;
}

static void terminal_start(AcpAgent *a, const char *raw_id, const char *line, const char *cwd,
                           char *const *env, usize output_max) {
    const char *why = commands_refused(a);
    if (!why && a->terminal_count >= ACP_MAX_TERMINALS)
        why = "too many terminals are open: release one first";
    Command *c = NULL;
    if (!why) {
        ArenaMark scratch = scratch_begin(NULL);
        CommandSpec spec = {
            .command = line,
            .cwd = cwd,
            .writable = {a->env->root},
            .writable_count = 1,
            .protected_paths = {str_cstr(scratch.arena,
                                         str_fmt(scratch.arena, "%s/.git", a->env->root))},
            .protected_count = 1,
            .reopened_count = a->env->git_open_count,
            .reopened_files = a->env->git_open_files,
            .sealed_count = a->env->git_sealed_count,
            .confined = !a->env->unconfined,
            .network = a->env->network,
            .env = env,
            .timeout_ms = a->env->timeout_ms ? a->env->timeout_ms : TOOL_COMMAND_TIMEOUT * 1000,
            .output_max = output_max};
        memcpy(spec.reopened, a->env->git_open, sizeof spec.reopened);
        memcpy(spec.sealed, a->env->git_sealed, sizeof spec.sealed);
        c = command_start(&spec, a->wake, a->user, &why);
        scratch_end(scratch);
    }
    if (!c) {
        fail_to(a, raw_id, why ? why : "the command cannot be started");
        return;
    }
    AcpTerminal *t = &a->terminals[a->terminal_count++];
    *t = (AcpTerminal){.command = c};
    snprintf(t->id, sizeof t->id, "term-%llu", (unsigned long long)++a->terminals_made);
    char result[64];
    snprintf(result, sizeof result, "{\"terminalId\":\"%s\"}", t->id);
    respond_to(a, raw_id, str_from_cstr(result));
}

static void run_answered(AcpAgent *a, bool allow) {
    if (!a->run.request) return;
    if (allow)
        terminal_start(a, a->run.request, a->run.line, a->run.cwd, a->run.env, a->run.output_max);
    else
        fail_to(a, a->run.request, "the person declined to run this command");
    run_free(&a->run);
}

// terminal/create: a command line from command and args, each quoted for the shell.
static void terminal_create(AcpAgent *a, const JsonValue *id, const JsonValue *params,
                            Arena *arena) {
    const char *why = commands_refused(a);
    const JsonValue *command = json_get(params, "command"), *args = json_get(params, "args");
    const JsonValue *env = json_get(params, "env"), *cwd = json_get(params, "cwd");
    if (!why && (!command || command->type != JSON_STRING || !command->string.len ||
                 command->string.len > 4096 || memchr(command->string.ptr, 0, command->string.len)))
        why = "command has to be a program's name or path";
    if (!why && args && (args->type != JSON_ARRAY || args->item_count > 256))
        why = "args has to be a list of words";
    if (!why && env && (env->type != JSON_ARRAY || env->item_count > 64))
        why = "env has to be a list of names and values";
    Str line = why ? S("") : command_quote(arena, command->string);
    // The words as they are, for the person's rules: no shell reads them.
    Str plain = why ? S("") : command->string;
    for (u32 i = 0; !why && args && i < args->item_count; i++) {
        const JsonValue *w = args->items[i];
        if (w->type != JSON_STRING || w->string.len > 20000 ||
            memchr(w->string.ptr ? w->string.ptr : "", 0, w->string.len)) {
            why = "args has to be a list of words";
        } else {
            line = str_fmt(arena, "%.*s %.*s", STR_ARG(line),
                           STR_ARG(command_quote(arena, w->string)));
            plain = str_fmt(arena, "%.*s %.*s", STR_ARG(plain), STR_ARG(w->string));
        }
    }
    const char *denied = why ? NULL : tool_command_denied(a->env, plain);
    if (denied)
        why = str_cstr(arena,
                       str_fmt(arena, "the person's rules refuse commands with \"%s\"", denied));
    char **vars = calloc((env ? env->item_count : 0) + TOOL_GIT_ENV_COUNT + 1, sizeof *vars);
    ASSERT(vars);
    u32 n = 0;
    // In a worktree, git's upkeep is off first: the agent's own variables come after, and win.
    for (u32 i = 0; !why && a->env->git_open_count && i < TOOL_GIT_ENV_COUNT; i++)
        vars[n++] = strdup(tool_git_env()[i]);
    for (u32 i = 0; !why && env && i < env->item_count; i++) {
        Str name = json_str(json_get(env->items[i], "name"), S(""));
        Str value = json_str(json_get(env->items[i], "value"), S(""));
        bool ok = name.len && name.len < 128 && !(name.ptr[0] >= '0' && name.ptr[0] <= '9') &&
                  value.len < 32768 && !memchr(value.ptr ? value.ptr : "", 0, value.len);
        for (usize k = 0; ok && k < name.len; k++) {
            char c = name.ptr[k];
            ok = c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9');
        }
        if (!ok)
            why = "an environment variable's name or value cannot be used";
        else
            vars[n++] =
                strdup(str_cstr(arena, str_fmt(arena, "%.*s=%.*s", STR_ARG(name), STR_ARG(value))));
    }
    // Its folder: the thread's, or one inside it.
    char *dir = NULL;
    if (!why && cwd && cwd->type == JSON_STRING && cwd->string.len)
        dir = tool_resolve(a->env->root, cwd->string, arena, &why);
    else if (!why)
        dir = str_cstr(arena, str_from_cstr(a->env->root));
    i64 limit = json_int(json_get(params, "outputByteLimit"), (i64)COMMAND_OUTPUT_MAX);
    usize output_max = (usize)CLAMP(limit, 1024, (i64)COMMAND_OUTPUT_MAX);
    if (!why && (a->run.request || (a->question.request && !a->run_question)))
        why = "a question is open already: try again once it is answered";
    if (why) {
        for (char **e = vars; *e; e++) free(*e);
        free(vars);
        rpc_peer_fail(&a->peer, id, -32000, why);
        return;
    }
    char *raw = raw_of(id), *line_c = str_cstr(arena, line);
    if (!tool_needs_approval(a->env, S("run_command"), plain)) {
        terminal_start(a, raw, line_c, dir, vars, output_max);
        free(raw);
        for (char **e = vars; *e; e++) free(*e);
        free(vars);
        return;
    }
    // Asked of the person first, as Wye's own question.
    a->run = (AcpPendingRun){raw, strdup(line_c), strdup(dir), vars, output_max};
    AcpQuestion q = {.request = ++a->questions, .count = 2};
    snprintf(q.title, sizeof q.title, "Run %.*s?", (int)MIN(line.len, 180), line.ptr);
    snprintf(q.options[0].id, sizeof q.options[0].id, "wye-run");
    snprintf(q.options[0].name, sizeof q.options[0].name, "%s",
             a->env->unconfined ? "Run (not confined: this system has no sandbox)" : "Run");
    snprintf(q.options[0].kind, sizeof q.options[0].kind, "allow_once");
    snprintf(q.options[1].id, sizeof q.options[1].id, "wye-refuse");
    snprintf(q.options[1].name, sizeof q.options[1].name, "Refuse");
    snprintf(q.options[1].kind, sizeof q.options[1].kind, "reject_once");
    Str rule = a->env->unconfined ? S("") : cmdrules_suggest(arena, plain);
    if (rule.len && rule.len < sizeof q.rule && rule.len <= 50) {
        memcpy(q.rule, rule.ptr, rule.len);
        snprintf(q.options[2].id, sizeof q.options[2].id, "wye-always");
        snprintf(q.options[2].name, sizeof q.options[2].name, "Always Run \"%.50s\" Here", q.rule);
        snprintf(q.options[2].kind, sizeof q.options[2].kind, "allow_always");
        q.count = 3;
    }
    a->question = q;
    a->run_question = true;
    a->transcript.revision++;
}

static void exit_status(ByteBuf *out, AcpTerminal *t) {
    int status;
    if (!command_poll(t->command, &status)) return;
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "exitCode");
    if (status >= 0)
        json_write_int(&w, status);
    else
        json_write_null(&w);
    json_key(&w, "signal");
    if (status < 0)
        json_write_str(&w, S("SIGKILL"));
    else
        json_write_null(&w);
    json_end_object(&w);
}

static void terminal_request(AcpAgent *a, Str method, const JsonValue *id, const JsonValue *params,
                             Arena *arena) {
    AcpTerminal *t = terminal_by_id(a, params);
    if (!t) {
        rpc_peer_fail(&a->peer, id, -32602, "no such terminal");
        return;
    }
    ByteBuf out = {0};
    if (str_eq(method, S("terminal/output"))) {
        bool cut = false;
        Str text = command_output(t->command, arena, &cut);
        text.len = utf8_valid_prefix(text);
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        json_key(&w, "output");
        json_write_str(&w, text);
        json_key(&w, "truncated");
        json_write_bool(&w, cut);
        ByteBuf status = {0};
        exit_status(&status, t);
        if (status.len) {
            json_key(&w, "exitStatus");
            json_write_raw(&w, (Str){(const char *)status.items, status.len});
        }
        array_free(&status);
        json_end_object(&w);
        rpc_peer_respond(&a->peer, id, (Str){(const char *)out.items, out.len});
    } else if (str_eq(method, S("terminal/wait_for_exit"))) {
        exit_status(&out, t);
        if (out.len) {
            rpc_peer_respond(&a->peer, id, (Str){(const char *)out.items, out.len});
        } else {
            free(t->waiting);
            t->waiting = raw_of(id); // answered when it ends (acp_poll)
        }
    } else if (str_eq(method, S("terminal/kill"))) {
        command_kill(t->command);
        rpc_peer_respond(&a->peer, id, S("{}"));
    } else {
        // terminal/release: killed if it still runs, and forgotten.
        if (t->waiting) fail_to(a, t->waiting, "the terminal was released");
        free(t->waiting);
        command_free(t->command);
        *t = a->terminals[--a->terminal_count];
        rpc_peer_respond(&a->peer, id, S("{}"));
    }
    array_free(&out);
}

// The last lines of a terminal's output, under the tool call that shows it.
static void terminal_show(AcpAgent *a, AcpTerminal *t) {
    if (!t->note[0]) return;
    Note *n = transcript_find(&a->transcript, str_from_cstr(t->note));
    if (!n) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = command_output(t->command, scratch.arena, NULL);
    if (text.len == t->shown) {
        scratch_end(scratch);
        return;
    }
    t->shown = text.len;
    text.len = utf8_valid_prefix(text);
    usize start = text.len;
    for (u32 lines = 0; start > 0 && lines < 20;) {
        start--;
        if (text.ptr[start] == '\n' && start + 1 < text.len) lines++;
    }
    if (start) start++;
    Str detail = fenced(scratch.arena, str_sub(text, start, text.len), S(""));
    array_clear(&n->detail);
    array_append(&n->detail, (const u8 *)detail.ptr, detail.len);
    note_touch(n);
    a->transcript.revision++;
    scratch_end(scratch);
}

static void terminals_tick(AcpAgent *a) {
    for (u32 i = 0; i < a->terminal_count; i++) {
        AcpTerminal *t = &a->terminals[i];
        terminal_show(a, t);
        if (!t->waiting) continue;
        ByteBuf out = {0};
        exit_status(&out, t);
        if (out.len) {
            respond_to(a, t->waiting, (Str){(const char *)out.items, out.len});
            free(t->waiting);
            t->waiting = NULL;
        }
        array_free(&out);
    }
}

// The agent's plan for the turn, as a list with a mark for each step done, in one note that
// each new plan replaces.
static void show_plan(AcpAgent *a, const JsonValue *entries) {
    if (!entries || entries->type != JSON_ARRAY || !entries->item_count) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("**Plan**\n");
    for (u32 i = 0; i < entries->item_count && i < 100; i++) {
        Str what = json_str(json_get(entries->items[i], "content"), S(""));
        Str status = json_str(json_get(entries->items[i], "status"), S(""));
        what = str_sub(what, 0, MIN(MIN(str_find_char(what, '\n'), what.len), 300));
        what.len = utf8_valid_prefix(what);
        text = str_fmt(scratch.arena, "%.*s\n- [%s] %.*s%s", STR_ARG(text),
                       str_eq(status, S("completed")) ? "x" : " ", STR_ARG(what),
                       str_eq(status, S("in_progress")) ? " *(under way)*" : "");
    }
    Note *n = a->plan_note && a->plan_note <= a->transcript.notes.len
                  ? &a->transcript.notes.items[a->plan_note - 1]
                  : NULL;
    if (n && n->kind == NOTE_INFO) {
        array_clear(&n->text);
        array_append(&n->text, (const u8 *)text.ptr, text.len);
        note_touch(n);
        a->transcript.revision++;
    } else {
        transcript_add(&a->transcript, NOTE_INFO, text);
        a->plan_note = a->transcript.notes.len;
    }
    scratch_end(scratch);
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

bool acp_tool_diff_path(const JsonValue *content, Str *path) {
    for (u32 i = content && content->type == JSON_ARRAY ? content->item_count : 0; i-- > 0;) {
        const JsonValue *c = content->items[i], *file = json_get(c, "path");
        if (!str_eq(json_str(json_get(c, "type"), S("")), S("diff"))) continue;
        if (!file || file->type != JSON_STRING || !file->string.len) continue;
        *path = file->string;
        return true;
    }
    return false;
}

bool acp_tool_location(const JsonValue *locations, Str *path, u32 *line) {
    for (u32 i = locations && locations->type == JSON_ARRAY ? locations->item_count : 0; i-- > 0;) {
        const JsonValue *at = locations->items[i], *file = json_get(at, "path");
        if (!file || file->type != JSON_STRING || !file->string.len) continue;
        i64 n = json_int(json_get(at, "line"), 0);
        *path = file->string;
        *line = n > 0 && n <= (i64)UINT32_MAX ? (u32)n : 0; // mutate: ignore: 0 gives 0 anyway
        return true;
    }
    return false;
}

ToolVisit acp_tool_visit(Str kind) {
    if (str_eq(kind, S("read"))) return TOOL_VISIT_READ;
    if (str_eq(kind, S("edit")) || str_eq(kind, S("delete")) || str_eq(kind, S("move")))
        return TOOL_VISIT_WRITE;
    if (str_eq(kind, S("execute"))) return TOOL_VISIT_RUN;
    return TOOL_VISIT_AT;
}

// A command is in the folder its words go to, if they name one: an agent that goes to a
// worktree of its own with `cd` says so only there.
static void visit_command(AcpAgent *a, const JsonValue *raw) {
    ArenaMark scratch = scratch_begin(NULL);
    Str command = json_str(json_get(raw, "command"), S("")), folder;
    if (cmdrules_folder(scratch.arena, str_from_cstr(a->env->root), command, &folder))
        a->env->visit(a->env->user, str_cstr(scratch.arena, folder), 0, 0, TOOL_VISIT_RUN);
    scratch_end(scratch); // mutate: ignore: only the scratch arena would grow
}

// Tells whoever follows the agent where a tool call says it is. Only while it answers: an
// agent that loads a session tells its old calls again, and nobody is to be led through those.
// A call that shows a diff changes that file whatever its kind says, and one with no
// locations is at the file of its diff.
static void visit_locations(AcpAgent *a, const JsonValue *locations, const JsonValue *content,
                            const JsonValue *raw, ToolVisit how, bool done) {
    Str path, diff;
    u32 line = 0;
    if (!a->env->visit || a->state != ACP_WORKING) return;
    bool diffs = acp_tool_diff_path(content, &diff);
    if (diffs) how = TOOL_VISIT_WRITE;
    if (how == TOOL_VISIT_WRITE && done) how = TOOL_VISIT_WROTE;
    if (how == TOOL_VISIT_RUN) {
        visit_command(a, raw);
        return;
    }
    if (!acp_tool_location(locations, &path, &line)) {
        if (!diffs) return;
        path = diff;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const char *why;
    char *abs = tool_resolve(a->env->root, path, scratch.arena, &why);
    if (abs) a->env->visit(a->env->user, abs, line, 0, how);
    scratch_end(scratch); // mutate: ignore: only the scratch arena would grow
}

static void on_update(AcpAgent *a, const JsonValue *params) {
    const JsonValue *u = json_get(params, "update");
    Str kind = json_str(json_get(u, "sessionUpdate"), S(""));
    bool message = str_eq(kind, S("agent_message_chunk"));
    if (str_eq(kind, S("user_message_chunk"))) {
        // Only an agent loading a session tells the person's own messages back.
        ArenaMark scratch = scratch_begin(NULL);
        Str text = acp_block_markdown(scratch.arena, json_get(u, "content"),
                                      a->image_dir[0] ? a->image_dir : NULL);
        if (text.len) transcript_append(&a->transcript, NOTE_USER, text);
        scratch_end(scratch);
    } else if (message || str_eq(kind, S("agent_thought_chunk"))) {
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
        // The kind comes with the call, and an update may leave it out.
        const JsonValue *call_kind = json_get(u, "kind");
        if (call_kind && call_kind->type == JSON_STRING)
            n->visit = (u8)acp_tool_visit(call_kind->string);
        note_touch(n);
        if (n->status != NOTE_FAILED)
            visit_locations(a, json_get(u, "locations"), content, json_get(u, "rawInput"),
                            (ToolVisit)n->visit, n->status == NOTE_DONE);
        // A terminal of Wye's in it: its output is shown under the call as it comes.
        for (u32 i = 0; content && content->type == JSON_ARRAY && i < content->item_count; i++) {
            if (!str_eq(json_str(json_get(content->items[i], "type"), S("")), S("terminal")))
                continue;
            AcpTerminal *t = terminal_by_id(a, content->items[i]);
            if (!t) continue;
            copy(t->note, sizeof t->note, id);
            t->shown = SIZE_MAX;
            terminal_show(a, t);
        }
        a->transcript.revision++;
    } else if (str_eq(kind, S("plan"))) {
        show_plan(a, json_get(u, "entries"));
    }
    // Modes and commands are not shown.
}

// session/new, or session/load of the one kept from before.
static void open_session(AcpAgent *a, bool load) {
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    if (load) {
        json_key(&w, "sessionId");
        json_write_str(&w, str_from_cstr(a->load));
    }
    json_key(&w, "cwd");
    json_write_str(&w, str_from_cstr(a->env->root));
    // The thread's browser, as a server the agent starts: every agent takes MCP's stdio ones.
    const char *const *offer = a->env->web ? a->env->web->offer : NULL;
    json_key(&w, "mcpServers");
    json_begin_array(&w);
    if (offer && offer[0]) {
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, S("wye-browser"));
        json_key(&w, "command");
        json_write_str(&w, str_from_cstr(offer[0]));
        json_key(&w, "args");
        json_begin_array(&w);
        for (u32 i = 1; offer[i]; i++) json_write_str(&w, str_from_cstr(offer[i]));
        json_end_array(&w);
        json_key(&w, "env");
        json_begin_array(&w);
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    i64 id = rpc_peer_request(&a->peer, load ? "session/load" : "session/new",
                              (Str){(const char *)params.items, params.len});
    if (load)
        a->load_id = id;
    else
        a->session_id = id;
    array_free(&params);
}

// The session is open: the prompt said before it goes, or the message that waited for a
// loaded session to be told again.
static void send_queued(AcpAgent *a) {
    if (a->queued) {
        send_prompt(a, a->queued);
        free(a->queued);
        a->queued = NULL;
    } else if (a->after_load) {
        a->after_load = false; // mutate: ignore (a session opens once: this runs once)
        take_next(a);
    }
}

// Codex answers every failure as "Internal error" and puts what went wrong in data.message.
static Str refusal_reason(const JsonValue *error) {
    Str detail = json_str(json_get(json_get(error, "data"), "message"), S(""));
    if (detail.len) return detail;
    return json_str(json_get(error, "message"), S("no reason given"));
}

// Codex does not use the protocol's code when its sign-in has expired: it marks the internal
// error "unauthorized" instead.
static bool refused_for_sign_in(const JsonValue *error) {
    if (!error) return false;
    if (json_int(json_get(error, "code"), 0) == AUTH_REQUIRED) // mutate: ignore (any default)
        return true;
    return str_eq(json_str(json_get(json_get(error, "data"), "codex_error_info"), S("")),
                  S("unauthorized"));
}

static void on_response(AcpAgent *a, const JsonValue *msg) {
    i64 id = json_int(json_get(msg, "id"), 0);
    const JsonValue *result = json_get(msg, "result"), *error = json_get(msg, "error");
    char why[240];
    Str said = refusal_reason(error);
    snprintf(why, sizeof why, "the agent refused: %.*s", (int)MIN(said.len, 180), said.ptr);
    bool unsigned_in = refused_for_sign_in(error);
    if (id && id == a->auth_id) {
        a->auth_id = 0;
        if (error) {
            transcript_add(&a->transcript, NOTE_ERROR, str_from_cstr(why));
            auth_ask(a);
        } else {
            auth_finished(a);
        }
        a->transcript.revision++;
    } else if (id && id == a->init_id) {
        a->init_id = 0;
        if (error || !result) {
            failed(a, why);
            return;
        }
        const JsonValue *prompt =
            json_get(json_get(result, "agentCapabilities"), "promptCapabilities");
        a->images_known = true;
        a->takes_images = json_bool(json_get(prompt, "image"), false);
        a->takes_audio = json_bool(json_get(prompt, "audio"), false);
        a->takes_context = json_bool(json_get(prompt, "embeddedContext"), false);
        a->can_load =
            json_bool(json_get(json_get(result, "agentCapabilities"), "loadSession"), false);
        read_auth_methods(a, json_get(result, "authMethods"));
        if (a->load[0] && a->can_load)
            open_session(a, true);
        else
            open_session(a, false);
    } else if (id && id == a->load_id) {
        a->load_id = 0;
        if (unsigned_in) {
            // Not forgotten: it is loaded once somebody has signed in.
            auth_needed(a, said);
            return;
        }
        if (error) {
            // The agent forgot it: what it may have told again goes, the copy kept stays.
            transcript_clear(&a->transcript);
            show_history(a, "The agent could not load its earlier session: it starts a new one "
                            "and does not remember the conversation above.");
            open_session(a, false);
            return;
        }
        // It told the whole conversation again: the copy kept is not needed, but for when
        // each thing was said and what the person pinned, which the telling does not carry.
        transcript_take_kept(&a->transcript, &a->history);
        transcript_clear(&a->history);
        copy(a->session, sizeof a->session, str_from_cstr(a->load));
        a->state = ACP_READY;
        read_config_options(a, json_get(result, "configOptions"));
        read_models_list(a, json_get(result, "models"));
        a->transcript.revision++;
        send_queued(a);
    } else if (id && id == a->session_id) {
        a->session_id = 0;
        Str session = json_str(json_get(result, "sessionId"), S(""));
        if (unsigned_in && a->auth_count) {
            // The session is asked for again once somebody has signed in.
            auth_needed(a, said);
            return;
        }
        if (error || !session.len || session.len >= sizeof a->session) {
            // Most often: the agent wants its own sign-in done first.
            failed(a, error ? why : "the agent opened no session");
            return;
        }
        copy(a->session, sizeof a->session, session);
        a->state = ACP_READY;
        if (a->history.notes.len)
            show_history(a, a->load[0] && !a->can_load
                                ? "This agent cannot load an earlier session: it starts a new "
                                  "one and does not remember the conversation above."
                                : "A new session: the agent does not remember the conversation "
                                  "above.");
        read_config_options(a, json_get(result, "configOptions"));
        read_models_list(a, json_get(result, "models"));
        send_queued(a);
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
            if (a->transcript.notes.items[i].status == NOTE_RUNNING) {
                a->transcript.notes.items[i].status = NOTE_DONE;
                note_touch(&a->transcript.notes.items[i]);
            }
        usize notes = a->transcript.notes.len;
        if (unsigned_in)
            auth_needed(a, said); // the sign-in expired, or somebody signed out
        else if (error)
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
            } else if (str_eq(method, S("terminal/create"))) {
                terminal_create(a, id, params, scratch.arena);
            } else if (str_eq(method, S("terminal/output")) ||
                       str_eq(method, S("terminal/wait_for_exit")) ||
                       str_eq(method, S("terminal/kill")) ||
                       str_eq(method, S("terminal/release"))) {
                terminal_request(a, method, id, params, scratch.arena);
            } else {
                rpc_peer_fail(&a->peer, id, -32601, "not supported");
            }
        } else if (r < 0) {
            failed(a, "the agent's program stopped");
        }
        scratch_end(scratch);
        if (r <= 0 || a->state == ACP_FAILED) break;
    }
    terminals_tick(a);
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
