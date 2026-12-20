#include "ai/mcp.h"

#include "ai/mcp_http.h"
#include "net/oauth.h"

#include "base/base64.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

#define START_TIMEOUT_NS 30000000000ull
#define CALL_TIMEOUT_NS 120000000000ull
#define MAX_NOISE 1000 // lines of chatter on stdout before a server is given up on
#define MAX_RESTARTS 3 // sessions the server ended, in a row, before it is given up on
#define MAX_STEP_UPS 3 // sign-ins for a wider scope, before the refusal is taken as final
#define UI_PAGE_MAX MB(4)

// --- messages, one per line -----------------------------------------------------------------

int jsonl_next(const ByteBuf *in, usize *pos, usize max, Str *line) {
    usize start = *pos;
    const u8 *nl = start < in->len ? memchr(in->items + start, '\n', in->len - start) : NULL;
    if (!nl) return in->len - start > max ? -1 : 0;
    usize len = (usize)(nl - (in->items + start));
    *pos = start + len + 1;
    if (len > max) return -1;
    *line = str_trim((Str){(const char *)in->items + start, len});
    return 1;
}

bool rpc_peer_start(RpcPeer *p, char *const argv[], char *const env[], const char *cwd,
                    const char *log, void (*wake)(void *user), void *user) {
    *p = (RpcPeer){.next_id = 1};
    p->process = ai_process_start(argv, env, cwd, log, wake, user);
    if (!p->process) {
        p->closed = true;
        return false;
    }
    channel_set_limit(ai_process_channel(p->process), 2 * RPC_LINE_MAX);
    return true;
}

int rpc_peer_next(RpcPeer *p, Arena *arena, const JsonValue **message) {
    if (!p->process) return -1;
    for (;;) {
        Str line;
        int r = jsonl_next(&p->in, &p->pos, RPC_LINE_MAX, &line);
        if (r < 0) return -1;
        if (r == 0) {
            // Everything so far is used up: make room and look for more.
            if (p->pos) {
                memmove(p->in.items, p->in.items + p->pos, p->in.len - p->pos);
                p->in.len -= p->pos;
                p->pos = 0;
            }
            usize before = p->in.len;
            if (!p->closed && !channel_receive(ai_process_channel(p->process), &p->in))
                p->closed = true;
            if (p->in.len == before) return p->closed ? -1 : 0;
            continue;
        }
        if (!line.len) continue;
        // Some programs print a word of their own on stdout: not a reason to
        // stop, unless that is all they do.
        const JsonValue *v = line.ptr[0] == '{' ? json_parse(arena, line, NULL) : NULL;
        if (v && v->type == JSON_OBJECT) {
            *message = v;
            return 1;
        }
        if (++p->noise > MAX_NOISE) return -1;
    }
}

static void send_line(RpcPeer *p, ByteBuf *out) {
    array_push(out, '\n');
    if (p->process && !p->closed)
        channel_send(ai_process_channel(p->process), out->items, out->len);
    array_free(out);
}

static JsonWriter begin(ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    return w;
}

void rpc_write_request(ByteBuf *out, i64 id, const char *method, Str params) {
    JsonWriter w = begin(out);
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    if (params.len) {
        json_key(&w, "params");
        json_write_raw(&w, params);
    }
    json_end_object(&w);
}

void rpc_write_notify(ByteBuf *out, const char *method, Str params) {
    JsonWriter w = begin(out);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    if (params.len) {
        json_key(&w, "params");
        json_write_raw(&w, params);
    }
    json_end_object(&w);
}

void rpc_write_respond(ByteBuf *out, const JsonValue *id, Str result) {
    JsonWriter w = begin(out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, result.len ? result : S("{}"));
    json_end_object(&w);
}

void rpc_write_fail(ByteBuf *out, const JsonValue *id, int code, const char *message) {
    JsonWriter w = begin(out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, code);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    json_end_object(&w);
    json_end_object(&w);
}

i64 rpc_peer_request(RpcPeer *p, const char *method, Str params) {
    ByteBuf out = {0};
    i64 id = p->next_id++;
    rpc_write_request(&out, id, method, params);
    send_line(p, &out);
    return id;
}

void rpc_peer_notify(RpcPeer *p, const char *method, Str params) {
    ByteBuf out = {0};
    rpc_write_notify(&out, method, params);
    send_line(p, &out);
}

void rpc_peer_respond(RpcPeer *p, const JsonValue *id, Str result) {
    ByteBuf out = {0};
    rpc_write_respond(&out, id, result);
    send_line(p, &out);
}

void rpc_peer_fail(RpcPeer *p, const JsonValue *id, int code, const char *message) {
    ByteBuf out = {0};
    rpc_write_fail(&out, id, code, message);
    send_line(p, &out);
}

void rpc_peer_stop(RpcPeer *p) {
    ai_process_stop(p->process, 300);
    p->process = NULL;
    p->closed = true;
    array_free(&p->in);
}

// --- reading answers --------------------------------------------------------------------------

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

McpPermission mcp_permission_parse(Str s, bool *ok) {
    *ok = true;
    if (str_eq(s, S("allow"))) return MCP_ALLOW;
    if (str_eq(s, S("deny"))) return MCP_DENY;
    *ok = str_eq(s, S("ask"));
    return MCP_ASK;
}

const char *mcp_permission_name(McpPermission p) {
    return p == MCP_ALLOW ? "allow" : p == MCP_DENY ? "deny" : "ask";
}

void mcp_tool_free(McpTool *t) {
    free(t->name);
    free(t->description);
    free(t->schema);
    free(t->ui_resource);
}

// Who may call a tool: its _meta.ui.visibility, both when it says nothing usable.
static u8 visibility_of(const JsonValue *ui) {
    const JsonValue *v = json_get(ui, "visibility");
    if (!v || v->type != JSON_ARRAY) return MCP_VISIBLE_MODEL | MCP_VISIBLE_APP;
    u8 bits = 0;
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (str_eq(s, S("model"))) bits |= MCP_VISIBLE_MODEL;
        if (str_eq(s, S("app"))) bits |= MCP_VISIBLE_APP;
    }
    return bits;
}

u32 mcp_parse_tools(const JsonValue *result, McpTool *out, u32 max) {
    const JsonValue *tools = json_get(result, "tools");
    u32 n = 0;
    for (u32 i = 0; tools && tools->type == JSON_ARRAY && i < tools->item_count && n < max; i++) {
        const JsonValue *t = tools->items[i];
        Str name = json_str(json_get(t, "name"), S(""));
        const JsonValue *schema = json_get(t, "inputSchema");
        if (!name.len || name.len > 128) continue;
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        json_write_value(&w, schema);
        // A tool needs an object for its input; one that is absurdly large is left out.
        bool usable = schema && schema->type == JSON_OBJECT && raw.len <= KB(64);
        if (schema && schema->type == JSON_OBJECT && !usable) {
            array_free(&raw);
            continue;
        }
        Str description = json_str(json_get(t, "description"), S(""));
        const JsonValue *meta = json_get(t, "_meta");
        const JsonValue *ui = json_get(meta, "ui");
        Str resource = json_str(json_get(ui, "resourceUri"), S(""));
        if (!resource.len) resource = json_str(json_get(meta, "ui/resourceUri"), S("")); // older
        bool page = str_starts_with(resource, S("ui://")) && resource.len <= 1024;
        out[n++] = (McpTool){
            .name = dup_str(name),
            .description = dup_str(str_sub(description, 0, MIN(description.len, KB(4)))),
            .schema = dup_str(usable ? (Str){(const char *)raw.items, raw.len}
                                     : S("{\"type\":\"object\"}")),
            .ui_resource = page ? dup_str(resource) : NULL,
            .visibility = visibility_of(ui),
            .read_only = json_bool(json_path(t, "annotations.readOnlyHint"), false),
        };
        array_free(&raw);
    }
    return n;
}

static void append_cut(ByteBuf *out, Str text, bool *cut) {
    if (*cut) return;
    if (out->len) array_push(out, '\n');
    usize room = MCP_MAX_RESULT > out->len ? MCP_MAX_RESULT - out->len : 0;
    array_append(out, (const u8 *)text.ptr, MIN(text.len, room));
    if (text.len > room) {
        static const char note[] = "\n[cut: the result was too long]";
        array_append(out, (const u8 *)note, sizeof note - 1);
        *cut = true;
    }
}

Str mcp_parse_result(const JsonValue *result, Arena *arena, bool *is_error) {
    const JsonValue *content = json_get(result, "content");
    ByteBuf out = {0};
    bool cut = false;
    *is_error = json_bool(json_get(result, "isError"), false);
    for (u32 i = 0; content && content->type == JSON_ARRAY && i < content->item_count; i++) {
        const JsonValue *c = content->items[i];
        Str type = json_str(json_get(c, "type"), S(""));
        Str text;
        if (str_eq(type, S("text"))) {
            text = json_str(json_get(c, "text"), S(""));
        } else if (str_eq(type, S("resource")) && json_path(c, "resource.text")) {
            text = json_str(json_path(c, "resource.text"), S(""));
        } else if (str_eq(type, S("resource_link")) || str_eq(type, S("resource"))) {
            Str uri = json_str(json_get(c, "uri"), json_str(json_path(c, "resource.uri"), S("")));
            text = str_fmt(arena, "[a resource: %.*s]", (int)MIN(uri.len, 1024), uri.ptr);
        } else {
            text = str_fmt(arena, "[%.*s content was left out]", (int)MIN(type.len, 32), type.ptr);
        }
        append_cut(&out, text, &cut);
    }
    // A result that is structured data alone is given as its JSON.
    const JsonValue *structured = json_get(result, "structuredContent");
    if (!out.len && structured) {
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        json_write_value(&w, structured);
        append_cut(&out, (Str){(const char *)raw.items, raw.len}, &cut);
        array_free(&raw);
    }
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

bool mcp_parse_ui_resource(const JsonValue *result, Str uri, Arena *arena, Str *html, Str *meta) {
    const JsonValue *contents = json_get(result, "contents");
    for (u32 i = 0; contents && contents->type == JSON_ARRAY && i < contents->item_count; i++) {
        const JsonValue *c = contents->items[i];
        Str type = json_str(json_get(c, "mimeType"), S(""));
        Str at = json_str(json_get(c, "uri"), uri);
        if (!str_eq(type, S(MCP_APPS_MIME)) || !str_eq(at, uri)) continue;
        const JsonValue *text = json_get(c, "text"), *blob = json_get(c, "blob");
        if (text && text->type == JSON_STRING) {
            *html = str_dup(arena, text->string);
        } else if (blob && blob->type == JSON_STRING) {
            if (!base64_decode(arena, blob->string, html)) return false;
        } else {
            return false;
        }
        if (html->len > UI_PAGE_MAX) return false;
        const JsonValue *ui = json_path(c, "_meta.ui");
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        if (ui && ui->type == JSON_OBJECT)
            json_write_value(&w, ui);
        else
            json_write_raw(&w, S("{}"));
        *meta = str_dup(arena, (Str){(const char *)raw.items, raw.len});
        array_free(&raw);
        return true;
    }
    return false;
}

// --- a server -----------------------------------------------------------------------------------

typedef struct McpCall {
    u64 number;
    i64 id; // of the request; 0 once answered
    u64 started_ns;
    bool tool;  // a tools/call of the model's: its text is made from the result
    char *text; // the text, or an error's message
    char *raw;  // the result, as JSON
    bool done, is_error;
} McpCall;

typedef Array(McpTool) McpToolList;

typedef struct UiPage {
    char *uri;
    u64 request; // reading it; 0 once read
    char *html, *meta, *error;
} UiPage;

struct McpServer {
    char name[64];
    // The transport: a program, or an address.
    RpcPeer peer;
    McpHttp *http;
    i64 next_id; // of an address's requests
    McpState state;
    char error[400];
    char version[32]; // agreed in initialize
    i64 init_id, list_id;
    u32 pages, restarts;
    u64 started_ns;
    McpToolList tools;
    McpToolList listing; // a new list, while its pages arrive
    u32 revision;
    Array(McpCall) calls;
    u64 next_call;
    Array(UiPage) pages_ui;
    // Settings.
    McpPermission permission;
    Array(McpToolRule) rules; // the tool names owned
    bool apps;
    // Signing in.
    bool remote; // an address, usable or not
    char url[OAUTH_URL_MAX];
    char *auth_dir;
    char client_id[512], client_secret[512], scope[1024];
    u16 callback_port;
    OAuthStore store;
    bool has_store;
    OAuthChallenge challenge;
    OAuthFlow *flow; // a sign-in, or a renewal of the token
    bool refreshing; // the flow is a renewal
    bool refreshed;  // the token was renewed since it last worked: a 401 now means sign in
    u32 step_ups;
    void (*wake)(void *user);
    void *user;
};

static void server_set_error(McpServer *s, const char *why) {
    snprintf(s->error, sizeof s->error, "%s", why);
}

// Every call under way is answered with this.
static void fail_calls(McpServer *s, const char *why) {
    for (usize i = 0; i < s->calls.len; i++) {
        McpCall *c = &s->calls.items[i];
        if (c->done) continue;
        c->done = c->is_error = true;
        c->text = dup_str(str_from_cstr(why));
    }
    for (usize i = 0; i < s->pages_ui.len; i++) {
        UiPage *p = &s->pages_ui.items[i];
        if (!p->request) continue;
        p->request = 0;
        p->error = dup_str(str_from_cstr(why));
    }
}

static void server_failed(McpServer *s, const char *why) {
    if (s->state == MCP_FAILED) return;
    s->state = MCP_FAILED;
    server_set_error(s, why);
    fail_calls(s, "the server stopped before it answered");
}

static i64 send_request(McpServer *s, const char *method, Str params) {
    if (!s->http) return rpc_peer_request(&s->peer, method, params);
    ByteBuf out = {0};
    i64 id = s->next_id++;
    rpc_write_request(&out, id, method, params);
    mcp_http_send(s->http, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return id;
}

static void send_notify(McpServer *s, const char *method, Str params) {
    if (!s->http) {
        rpc_peer_notify(&s->peer, method, params);
        return;
    }
    ByteBuf out = {0};
    rpc_write_notify(&out, method, params);
    mcp_http_send(s->http, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static void send_respond(McpServer *s, const JsonValue *id, Str result) {
    if (!s->http) {
        rpc_peer_respond(&s->peer, id, result);
        return;
    }
    ByteBuf out = {0};
    rpc_write_respond(&out, id, result);
    mcp_http_send(s->http, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static void send_fail(McpServer *s, const JsonValue *id, int code, const char *message) {
    if (!s->http) {
        rpc_peer_fail(&s->peer, id, code, message);
        return;
    }
    ByteBuf out = {0};
    rpc_write_fail(&out, id, code, message);
    mcp_http_send(s->http, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static void initialize(McpServer *s) {
    s->state = MCP_STARTING;
    s->started_ns = os_now_ns();
    s->list_id = 0;
    s->init_id = send_request(
        s, "initialize",
        s->apps ? S("{\"protocolVersion\":\"" MCP_VERSION "\",\"capabilities\":{\"extensions\":{"
                    "\"" MCP_APPS_EXTENSION "\":{\"mimeTypes\":[\"" MCP_APPS_MIME "\"]}}},"
                    "\"clientInfo\":{\"name\":\"wye\",\"version\":\"0.9\"}}")
                : S("{\"protocolVersion\":\"" MCP_VERSION "\",\"capabilities\":{},"
                    "\"clientInfo\":{\"name\":\"wye\",\"version\":\"0.9\"}}"));
}

static McpPermission permission_for(const McpServer *s, Str tool) {
    for (usize i = 0; i < s->rules.len; i++)
        if (str_eq(str_from_cstr(s->rules.items[i].tool), tool))
            return s->rules.items[i].permission;
    return s->permission;
}

void mcp_set_permission(McpServer *s, Str tool, McpPermission permission) {
    for (usize i = 0; i < s->tools.len; i++)
        if (str_eq(str_from_cstr(s->tools.items[i].name), tool))
            s->tools.items[i].permission = permission;
    for (usize i = 0; i < s->rules.len; i++) {
        if (!str_eq(str_from_cstr(s->rules.items[i].tool), tool)) continue;
        s->rules.items[i].permission = permission;
        return;
    }
    McpToolRule r = {dup_str(tool), permission};
    array_push(&s->rules, r);
}

static void tools_free(McpToolList *tools) {
    for (usize i = 0; i < tools->len; i++) mcp_tool_free(&tools->items[i]);
    array_free(tools);
}

static void list_page(McpServer *s, Str cursor) {
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    if (cursor.len) {
        json_key(&w, "cursor");
        json_write_str(&w, cursor);
    }
    json_end_object(&w);
    s->list_id = send_request(s, "tools/list", (Str){(const char *)params.items, params.len});
    array_free(&params);
}

static void list_tools(McpServer *s) {
    tools_free(&s->listing);
    s->pages = 0;
    list_page(s, S(""));
}

// The token in force, sent with every request; NULL for none.
static void use_token(McpServer *s) {
    if (s->http) mcp_http_set_token(s->http, s->has_store ? s->store.token.access_token : NULL);
}

static const char *store_path(McpServer *s, Arena *arena) {
    if (!s->auth_dir) return NULL;
    Str resource = oauth_canonical_resource(arena, str_from_cstr(s->url));
    return str_cstr(arena, oauth_store_path(arena, s->auth_dir, resource));
}

static void keep_store(McpServer *s) {
    ArenaMark scratch = scratch_begin(NULL);
    const char *path = store_path(s, scratch.arena);
    if (path) oauth_store_write(path, &s->store);
    scratch_end(scratch);
}

static void begin_refresh(McpServer *s) {
    oauth_flow_free(s->flow);
    s->flow = oauth_refresh_start(&s->store, s->wake, s->user);
    s->refreshing = true;
    s->refreshed = true;
    s->state = MCP_STARTING;
    s->started_ns = os_now_ns();
}

// The server wants a token, or a better one.
static void needs_sign_in(McpServer *s, const char *challenge, bool forbidden) {
    OAuthChallenge c;
    if (!oauth_parse_challenge(str_from_cstr(challenge), &c)) c = (OAuthChallenge){0};
    if (forbidden && strcmp(c.error, "insufficient_scope") != 0) return; // a refusal, not a scope
    s->challenge = c;
    if (!forbidden && s->has_store && s->store.token.refresh_token[0] && !s->refreshed) {
        begin_refresh(s);
        fail_calls(s, "the server's token was renewed: try again");
        return;
    }
    if (forbidden && ++s->step_ups > MAX_STEP_UPS) {
        fail_calls(s, "the server refused: the token lacks a scope it needs");
        return;
    }
    s->state = MCP_SIGN_IN;
    server_set_error(s,
                     forbidden ? "the server needs a wider sign-in" : "the server asks to sign in");
    fail_calls(s, "the server asks the person to sign in first (MCP Servers... in the Agent menu)");
}

McpServer *mcp_open(const McpConfig *cfg, void (*wake)(void *user), void *user) {
    McpServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    snprintf(s->name, sizeof s->name, "%s", cfg->name ? cfg->name : "");
    s->next_call = 1;
    s->next_id = 1;
    s->started_ns = os_now_ns();
    s->permission = cfg->permission;
    s->apps = cfg->apps;
    s->wake = wake;
    s->user = user;
    for (u32 i = 0; i < cfg->rule_count; i++) {
        McpToolRule r = {dup_str(str_from_cstr(cfg->rules[i].tool)), cfg->rules[i].permission};
        array_push(&s->rules, r);
    }
    if (cfg->url) {
        s->remote = true;
        // A token sent in the clear is a token given away: http:// only to this computer.
        if (!oauth_url_allowed(str_from_cstr(cfg->url))) {
            server_failed(s, "the address must be https://, or http:// on this computer");
            return s;
        }
        HttpUrl parsed;
        if (strlen(cfg->url) >= sizeof s->url ||
            !http_parse_url(str_from_cstr(cfg->url), &parsed)) {
            server_failed(s, "the address cannot be used");
            return s;
        }
        snprintf(s->url, sizeof s->url, "%s", cfg->url);
        snprintf(s->client_id, sizeof s->client_id, "%s", cfg->client_id ? cfg->client_id : "");
        snprintf(s->client_secret, sizeof s->client_secret, "%s",
                 cfg->client_secret ? cfg->client_secret : "");
        snprintf(s->scope, sizeof s->scope, "%s", cfg->scope ? cfg->scope : "");
        s->callback_port = cfg->callback_port;
        s->auth_dir = cfg->auth_dir ? dup_str(str_from_cstr(cfg->auth_dir)) : NULL;
        s->http =
            mcp_http_new(str_from_cstr(cfg->url), cfg->headers, cfg->header_count, wake, user);
        ArenaMark scratch = scratch_begin(NULL);
        const char *path = store_path(s, scratch.arena);
        Str resource = oauth_canonical_resource(scratch.arena, str_from_cstr(s->url));
        // A sign-in kept for another address under the same name does not count.
        s->has_store = path && oauth_store_read(path, &s->store) &&
                       str_eq(str_from_cstr(s->store.resource), resource) &&
                       s->store.token.access_token[0];
        scratch_end(scratch);
        use_token(s);
        bool expired = s->has_store && s->store.token.expires_at_ms &&
                       s->store.token.expires_at_ms < os_wall_ms() + 30000;
        if (expired && s->store.token.refresh_token[0])
            begin_refresh(s);
        else
            initialize(s);
        return s;
    }
    if (!cfg->argv || !cfg->argv[0] ||
        !rpc_peer_start(&s->peer, cfg->argv, cfg->env, cfg->cwd, cfg->log, wake, user)) {
        server_failed(s, "the program cannot be started");
        return s;
    }
    char named[80];
    snprintf(named, sizeof named, "MCP: %s", s->name);
    os_child_named(ai_process_pid(s->peer.process), named);
    initialize(s);
    return s;
}

McpServer *mcp_start(const char *name, char *const argv[], char *const env[], const char *cwd,
                     const char *log, void (*wake)(void *user), void *user) {
    McpConfig cfg = {
        .name = name, .argv = argv, .env = env, .cwd = cwd, .log = log, .permission = MCP_ALLOW};
    return mcp_open(&cfg, wake, user);
}

static McpCall *call_with_id(McpServer *s, i64 id) {
    for (usize i = 0; i < s->calls.len; i++)
        if (!s->calls.items[i].done && s->calls.items[i].id == id) return &s->calls.items[i];
    return NULL;
}

static Str written(const JsonValue *v, Arena *arena) {
    ByteBuf raw = {0};
    JsonWriter w = json_writer(&raw);
    json_write_value(&w, v);
    Str s = str_dup(arena, (Str){(const char *)raw.items, raw.len});
    array_free(&raw);
    return s;
}

static void poll_http_problem(McpServer *s);

static void on_response(McpServer *s, const JsonValue *msg, Arena *arena) {
    i64 id = json_int(json_get(msg, "id"), 0);
    const JsonValue *result = json_get(msg, "result"), *error = json_get(msg, "error");
    Str why = json_str(json_get(error, "message"), S("the server reported an error"));
    if (id == s->init_id && id) {
        s->init_id = 0;
        if (error || !result) {
            // An HTTP refusal (a sign-in, a session gone, a renewal) is dealt with apart.
            if (s->http) {
                poll_http_problem(s);
                if (s->state != MCP_STARTING || s->init_id || s->flow) return;
            }
            server_failed(s, "the server refused to start a session");
            return;
        }
        Str version = json_str(json_get(result, "protocolVersion"), S(MCP_VERSION));
        snprintf(s->version, sizeof s->version, "%.*s",
                 (int)MIN(version.len, sizeof s->version - 1), version.ptr);
        if (s->http) mcp_http_set_version(s->http, str_from_cstr(s->version));
        send_notify(s, "notifications/initialized", S(""));
        list_tools(s);
        if (s->http) mcp_http_listen(s->http);
        return;
    }
    if (id == s->list_id && id) {
        s->list_id = 0;
        if (!error && s->listing.len < MCP_MAX_TOOLS) {
            McpTool page[64];
            u32 room = (u32)MIN(MCP_MAX_TOOLS - s->listing.len, ARRAY_LEN(page));
            u32 n = mcp_parse_tools(result, page, room);
            for (u32 i = 0; i < n; i++) {
                page[i].permission = permission_for(s, str_from_cstr(page[i].name));
                array_push(&s->listing, page[i]);
            }
        }
        // A long list comes in pages.
        Str cursor = json_str(json_get(result, "nextCursor"), S(""));
        if (!error && cursor.len && cursor.len < 512 && ++s->pages < 40 &&
            s->listing.len < MCP_MAX_TOOLS) {
            list_page(s, cursor);
        } else {
            tools_free(&s->tools);
            s->tools = s->listing;
            memset(&s->listing, 0, sizeof s->listing);
            s->revision++;
            if (s->state == MCP_STARTING) s->state = MCP_READY; // with no tools, if none
            s->restarts = 0;
        }
        return;
    }
    for (usize i = 0; i < s->pages_ui.len; i++) {
        UiPage *p = &s->pages_ui.items[i];
        if (!p->request || (i64)p->request != id) continue;
        p->request = 0;
        Str html, meta;
        if (error || !result)
            p->error = dup_str(str_sub(why, 0, MIN(why.len, 400)));
        else if (mcp_parse_ui_resource(result, str_from_cstr(p->uri), arena, &html, &meta)) {
            p->html = dup_str(html);
            p->meta = dup_str(meta);
        } else
            p->error = dup_str(S("the server's page is not an MCP App's HTML"));
        return;
    }
    McpCall *c = call_with_id(s, id);
    if (!c) return;
    c->done = true;
    c->id = 0;
    if (error || !result) {
        c->is_error = true;
        c->text = dup_str(str_sub(why, 0, MIN(why.len, 2000)));
    } else {
        c->raw = dup_str(written(result, arena));
        if (c->tool) c->text = dup_str(mcp_parse_result(result, arena, &c->is_error));
    }
}

static void on_message(McpServer *s, const JsonValue *msg, Arena *arena) {
    const JsonValue *method = json_get(msg, "method"), *id = json_get(msg, "id");
    Str name = json_str(method, S(""));
    if (!method) {
        on_response(s, msg, arena);
    } else if (id && str_eq(name, S("ping"))) {
        send_respond(s, id, S("{}"));
    } else if (id) { // a request for something this client does not offer
        send_fail(s, id, -32601, "not supported");
    } else if (str_eq(name, S("notifications/tools/list_changed")) && s->state == MCP_READY &&
               !s->list_id) {
        list_tools(s);
    }
}

static void poll_flow(McpServer *s) {
    if (!s->flow) return;
    OAuthState st = oauth_flow_poll(s->flow);
    if (st == OAUTH_DONE) {
        s->store = *oauth_flow_result(s->flow);
        s->has_store = true;
        keep_store(s);
        oauth_flow_free(s->flow);
        s->flow = NULL;
        bool renewed = s->refreshing;
        s->refreshing = false;
        if (!renewed) s->refreshed = false;
        s->error[0] = 0;
        use_token(s);
        mcp_http_reset(s->http);
        initialize(s);
    } else if (st == OAUTH_FAILED) {
        char why[400];
        snprintf(why, sizeof why, "%s", oauth_flow_error(s->flow));
        oauth_flow_free(s->flow);
        s->flow = NULL;
        // A renewal that fails leaves a sign-in to do; so does a sign-in that fails.
        s->refreshing = false;
        s->state = MCP_SIGN_IN;
        server_set_error(s, why);
        fail_calls(s, "the server asks the person to sign in first");
    }
}

static void poll_http_problem(McpServer *s) {
    char challenge[2048];
    McpHttpProblem p = mcp_http_problem(s->http, challenge, sizeof challenge);
    if (p == MCP_HTTP_UNAUTHORIZED) {
        needs_sign_in(s, challenge, false);
    } else if (p == MCP_HTTP_FORBIDDEN) {
        needs_sign_in(s, challenge, true);
    } else if (p == MCP_HTTP_SESSION_GONE) {
        if (++s->restarts > MAX_RESTARTS) {
            server_failed(s, "the server keeps ending its sessions");
            return;
        }
        fail_calls(s, "the server ended the session: try again");
        mcp_http_reset(s->http);
        initialize(s);
    } else if (s->state == MCP_READY) {
        s->refreshed = false; // a token that works: a later 401 may renew it again
        s->step_ups = 0;
    }
}

void mcp_poll(McpServer *s) {
    if (s->state == MCP_FAILED) return;
    poll_flow(s);
    for (;;) {
        ArenaMark scratch = scratch_begin(NULL);
        const JsonValue *msg = NULL;
        int r = s->http ? mcp_http_next(s->http, scratch.arena, &msg)
                        : rpc_peer_next(&s->peer, scratch.arena, &msg);
        if (r > 0) {
            on_message(s, msg, scratch.arena);
        } else if (r < 0) {
            server_failed(s, "the server stopped");
        }
        scratch_end(scratch);
        if (r <= 0 || s->state == MCP_FAILED) break;
    }
    if (s->http && s->state != MCP_FAILED) poll_http_problem(s);
    u64 now = os_now_ns();
    if (s->state == MCP_STARTING && !s->flow && now - s->started_ns > START_TIMEOUT_NS)
        server_failed(s, "the server did not answer");
    for (usize i = 0; i < s->calls.len; i++) {
        McpCall *c = &s->calls.items[i];
        if (c->done || now - c->started_ns < CALL_TIMEOUT_NS) continue;
        c->done = c->is_error = true;
        c->text = dup_str(S("the server did not answer in time"));
    }
}

McpState mcp_state(const McpServer *s) {
    return s->flow && !s->refreshing ? MCP_SIGNING_IN : s->state;
}
const char *mcp_name(const McpServer *s) {
    return s->name;
}
const char *mcp_error(const McpServer *s) {
    return s->error;
}
bool mcp_is_remote(const McpServer *s) {
    return s->remote;
}
u32 mcp_tools_revision(const McpServer *s) {
    return s->revision;
}
u32 mcp_tool_count(const McpServer *s) {
    return s->state == MCP_READY ? (u32)s->tools.len : 0;
}
const McpTool *mcp_tool(const McpServer *s, u32 index) {
    return index < s->tools.len ? &s->tools.items[index] : NULL;
}
const McpTool *mcp_tool_named(const McpServer *s, Str name) {
    for (usize i = 0; i < s->tools.len; i++)
        if (str_eq(str_from_cstr(s->tools.items[i].name), name)) return &s->tools.items[i];
    return NULL;
}

static u64 add_call(McpServer *s, const char *method, Str params, bool tool) {
    McpCall c = {.number = s->next_call++, .started_ns = os_now_ns(), .tool = tool};
    if (s->state != MCP_READY) {
        c.done = c.is_error = true;
        c.text = dup_str(s->state == MCP_SIGN_IN || s->state == MCP_SIGNING_IN
                             ? S("the server asks the person to sign in first")
                             : S("the server is not running"));
    } else {
        c.id = send_request(s, method, params);
    }
    array_push(&s->calls, c);
    return c.number;
}

u64 mcp_call(McpServer *s, Str tool, Str arguments) {
    ByteBuf params = {0};
    JsonWriter w = json_writer(&params);
    json_begin_object(&w);
    json_key(&w, "name");
    json_write_str(&w, tool);
    json_key(&w, "arguments");
    json_write_raw(&w, arguments.len ? arguments : S("{}"));
    json_end_object(&w);
    u64 n = add_call(s, "tools/call", (Str){(const char *)params.items, params.len}, true);
    array_free(&params);
    return n;
}

u64 mcp_request(McpServer *s, const char *method, Str params) {
    return add_call(s, method, params.len ? params : S("{}"), false);
}

static McpCall *find_call(McpServer *s, u64 number, usize *index) {
    for (usize i = 0; i < s->calls.len; i++)
        if (s->calls.items[i].number == number) {
            *index = i;
            return &s->calls.items[i];
        }
    return NULL;
}

static void drop_call(McpServer *s, usize i) {
    free(s->calls.items[i].text);
    free(s->calls.items[i].raw);
    array_remove(&s->calls, i);
}

bool mcp_result_raw(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error, Str *raw) {
    usize i;
    McpCall *c = find_call(s, call, &i);
    *raw = S("");
    if (!c) {
        *text = S("no such call");
        *is_error = true;
        return true;
    }
    if (!c->done) return false;
    *text = str_dup(arena, str_from_cstr(c->text ? c->text : ""));
    if (c->raw) *raw = str_dup(arena, str_from_cstr(c->raw));
    *is_error = c->is_error;
    drop_call(s, i);
    return true;
}

bool mcp_result(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error) {
    Str raw;
    return mcp_result_raw(s, call, arena, text, is_error, &raw);
}

bool mcp_response(McpServer *s, u64 request, Arena *arena, Str *result, Str *error) {
    usize i;
    McpCall *c = find_call(s, request, &i);
    *result = *error = S("");
    if (!c) {
        *error = S("no such request");
        return true;
    }
    if (!c->done) return false;
    if (c->raw && !c->is_error)
        *result = str_dup(arena, str_from_cstr(c->raw));
    else
        *error = str_dup(arena, str_from_cstr(c->text ? c->text : "the request failed"));
    drop_call(s, i);
    return true;
}

bool mcp_ui_resource(McpServer *s, Str uri, Arena *arena, Str *html, Str *meta, Str *error) {
    *html = *meta = *error = S("");
    UiPage *page = NULL;
    for (usize i = 0; i < s->pages_ui.len && !page; i++)
        if (str_eq(str_from_cstr(s->pages_ui.items[i].uri), uri)) page = &s->pages_ui.items[i];
    if (!page) {
        if (!str_starts_with(uri, S("ui://")) || uri.len > 1024) {
            *error = S("not the address of an app's page");
            return false;
        }
        UiPage p = {.uri = dup_str(uri)};
        if (s->state != MCP_READY) {
            p.error = dup_str(S("the server is not running"));
        } else {
            ByteBuf params = {0};
            JsonWriter w = json_writer(&params);
            json_begin_object(&w);
            json_key(&w, "uri");
            json_write_str(&w, uri);
            json_end_object(&w);
            p.request = (u64)send_request(s, "resources/read",
                                          (Str){(const char *)params.items, params.len});
            array_free(&params);
        }
        array_push(&s->pages_ui, p);
        page = &array_last(&s->pages_ui);
    }
    if (page->error) {
        *error = str_dup(arena, str_from_cstr(page->error));
        // Asked again next time: the server may be back.
        free(page->uri);
        free(page->error);
        array_remove(&s->pages_ui, (usize)(page - s->pages_ui.items));
        return false;
    }
    if (page->request) return false;
    *html = str_dup(arena, str_from_cstr(page->html));
    *meta = str_dup(arena, str_from_cstr(page->meta));
    return true;
}

void mcp_sign_in(McpServer *s) {
    if (!s->http || s->state != MCP_SIGN_IN || (s->flow && !s->refreshing)) return;
    oauth_flow_free(s->flow);
    s->refreshing = false;
    OAuthFlowConfig cfg = {
        .endpoint = str_from_cstr(s->url),
        .challenge = s->challenge,
        .client_id = str_from_cstr(s->client_id),
        .client_secret = str_from_cstr(s->client_secret),
        // The person's scope, unless the server said which one it lacks.
        .scope = str_from_cstr(strcmp(s->challenge.error, "insufficient_scope") ? s->scope : ""),
        .callback_port = s->callback_port,
        .previous = s->has_store || s->store.client_id[0] ? &s->store : NULL};
    s->flow = oauth_flow_start(&cfg, s->wake, s->user);
    s->error[0] = 0;
    s->state = MCP_SIGN_IN;
}

const char *mcp_sign_in_url(const McpServer *s) {
    return s->flow && !s->refreshing ? oauth_flow_url(s->flow) : "";
}

void mcp_sign_out(McpServer *s) {
    if (!s->http) return;
    ArenaMark scratch = scratch_begin(NULL);
    const char *path = store_path(s, scratch.arena);
    if (path) os_remove_file(path);
    scratch_end(scratch);
    oauth_flow_free(s->flow);
    s->flow = NULL;
    s->refreshing = s->refreshed = false;
    memset(&s->store, 0, sizeof s->store);
    s->has_store = false;
    use_token(s);
    fail_calls(s, "the person signed out of the server");
    mcp_http_reset(s->http);
    initialize(s);
}

void mcp_stop(McpServer *s) {
    if (!s) return;
    if (s->http)
        mcp_http_free(s->http);
    else
        rpc_peer_stop(&s->peer);
    oauth_flow_free(s->flow);
    tools_free(&s->tools);
    tools_free(&s->listing);
    for (usize i = 0; i < s->calls.len; i++) {
        free(s->calls.items[i].text);
        free(s->calls.items[i].raw);
    }
    array_free(&s->calls);
    for (usize i = 0; i < s->pages_ui.len; i++) {
        UiPage *p = &s->pages_ui.items[i];
        free(p->uri);
        free(p->html);
        free(p->meta);
        free(p->error);
    }
    array_free(&s->pages_ui);
    for (usize i = 0; i < s->rules.len; i++) free((char *)s->rules.items[i].tool);
    array_free(&s->rules);
    free(s->auth_dir);
    memset(&s->store, 0, sizeof s->store);
    free(s);
}
