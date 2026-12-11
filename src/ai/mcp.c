#include "ai/mcp.h"

#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

#define MCP_VERSION "2025-06-18"
#define START_TIMEOUT_NS 30000000000ull
#define CALL_TIMEOUT_NS 120000000000ull
#define MAX_NOISE 1000 // lines of chatter on stdout before a server is given up on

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

i64 rpc_peer_request(RpcPeer *p, const char *method, Str params) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    i64 id = p->next_id++;
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    if (params.len) {
        json_key(&w, "params");
        json_write_raw(&w, params);
    }
    json_end_object(&w);
    send_line(p, &out);
    return id;
}

void rpc_peer_notify(RpcPeer *p, const char *method, Str params) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    if (params.len) {
        json_key(&w, "params");
        json_write_raw(&w, params);
    }
    json_end_object(&w);
    send_line(p, &out);
}

void rpc_peer_respond(RpcPeer *p, const JsonValue *id, Str result) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, result.len ? result : S("{}"));
    json_end_object(&w);
    send_line(p, &out);
}

void rpc_peer_fail(RpcPeer *p, const JsonValue *id, int code, const char *message) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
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

void mcp_tool_free(McpTool *t) {
    free(t->name);
    free(t->description);
    free(t->schema);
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
        out[n++] = (McpTool){
            dup_str(name), dup_str(str_sub(description, 0, MIN(description.len, KB(4)))),
            dup_str(usable ? (Str){(const char *)raw.items, raw.len} : S("{\"type\":\"object\"}"))};
        array_free(&raw);
    }
    return n;
}

Str mcp_parse_result(const JsonValue *result, Arena *arena, bool *is_error) {
    const JsonValue *content = json_get(result, "content");
    ByteBuf out = {0};
    *is_error = json_bool(json_get(result, "isError"), false);
    for (u32 i = 0; content && content->type == JSON_ARRAY && i < content->item_count; i++) {
        const JsonValue *c = content->items[i];
        Str type = json_str(json_get(c, "type"), S(""));
        Str text = str_eq(type, S("text")) ? json_str(json_get(c, "text"), S(""))
                                           : S("[content that is not text was left out]");
        if (out.len) array_push(&out, '\n');
        usize room = MCP_MAX_RESULT > out.len ? MCP_MAX_RESULT - out.len : 0;
        array_append(&out, (const u8 *)text.ptr, MIN(text.len, room));
        if (text.len > room) {
            static const char cut[] = "\n[cut: the result was too long]";
            array_append(&out, (const u8 *)cut, sizeof cut - 1);
            break;
        }
    }
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// --- a server -----------------------------------------------------------------------------------

typedef struct McpCall {
    u64 number;
    i64 id; // of the request; 0 once answered
    u64 started_ns;
    char *text;
    bool done, is_error;
} McpCall;

struct McpServer {
    char name[64];
    RpcPeer peer;
    McpState state;
    char error[200];
    i64 init_id, list_id;
    u32 pages;
    u64 started_ns;
    McpTool tools[MCP_MAX_TOOLS];
    u32 tool_count;
    Array(McpCall) calls;
    u64 next_call;
};

static void server_failed(McpServer *s, const char *why) {
    if (s->state == MCP_FAILED) return;
    s->state = MCP_FAILED;
    snprintf(s->error, sizeof s->error, "%s", why);
    for (usize i = 0; i < s->calls.len; i++) {
        McpCall *c = &s->calls.items[i];
        if (c->done) continue;
        c->done = c->is_error = true;
        c->text = dup_str(S("the server stopped before it answered"));
    }
}

McpServer *mcp_start(const char *name, char *const argv[], char *const env[], const char *cwd,
                     const char *log, void (*wake)(void *user), void *user) {
    McpServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    snprintf(s->name, sizeof s->name, "%s", name);
    s->next_call = 1;
    s->started_ns = os_now_ns();
    if (!argv || !argv[0] || !rpc_peer_start(&s->peer, argv, env, cwd, log, wake, user)) {
        server_failed(s, "the program cannot be started");
        return s;
    }
    char named[64];
    snprintf(named, sizeof named, "MCP: %s", name);
    os_child_named(ai_process_pid(s->peer.process), named);
    s->init_id = rpc_peer_request(&s->peer, "initialize",
                                  S("{\"protocolVersion\":\"" MCP_VERSION "\",\"capabilities\":{},"
                                    "\"clientInfo\":{\"name\":\"wye\",\"version\":\"0.9\"}}"));
    return s;
}

static void on_response(McpServer *s, const JsonValue *msg, Arena *arena) {
    i64 id = json_int(json_get(msg, "id"), 0);
    const JsonValue *result = json_get(msg, "result"), *error = json_get(msg, "error");
    Str why = json_str(json_get(error, "message"), S("the server reported an error"));
    if (id == s->init_id && id) {
        s->init_id = 0;
        if (error || !result) {
            server_failed(s, "the server refused to start a session");
            return;
        }
        rpc_peer_notify(&s->peer, "notifications/initialized", S(""));
        s->list_id = rpc_peer_request(&s->peer, "tools/list", S("{}"));
    } else if (id == s->list_id && id) {
        s->list_id = 0;
        if (!error)
            s->tool_count +=
                mcp_parse_tools(result, s->tools + s->tool_count, MCP_MAX_TOOLS - s->tool_count);
        // A long list comes in pages.
        Str cursor = json_str(json_get(result, "nextCursor"), S(""));
        if (!error && cursor.len && cursor.len < 512 && ++s->pages < 20 &&
            s->tool_count < MCP_MAX_TOOLS) {
            ByteBuf params = {0};
            JsonWriter w = json_writer(&params);
            json_begin_object(&w);
            json_key(&w, "cursor");
            json_write_str(&w, cursor);
            json_end_object(&w);
            s->list_id = rpc_peer_request(&s->peer, "tools/list",
                                          (Str){(const char *)params.items, params.len});
            array_free(&params);
        } else {
            s->state = MCP_READY; // with no tools at all, if it offers none
        }
    } else {
        for (usize i = 0; i < s->calls.len; i++) {
            McpCall *c = &s->calls.items[i];
            if (c->done || c->id != id) continue;
            c->done = true;
            if (error || !result) {
                c->is_error = true;
                c->text = dup_str(str_sub(why, 0, 2000));
            } else {
                c->text = dup_str(mcp_parse_result(result, arena, &c->is_error));
            }
        }
    }
}

void mcp_poll(McpServer *s) {
    if (s->state == MCP_FAILED) return;
    for (;;) {
        ArenaMark scratch = scratch_begin(NULL);
        const JsonValue *msg = NULL;
        int r = rpc_peer_next(&s->peer, scratch.arena, &msg);
        if (r > 0) {
            const JsonValue *method = json_get(msg, "method"), *id = json_get(msg, "id");
            if (!method)
                on_response(s, msg, scratch.arena);
            else if (id && str_eq(json_str(method, S("")), S("ping")))
                rpc_peer_respond(&s->peer, id, S("{}"));
            else if (id) // a request for something this client does not offer
                rpc_peer_fail(&s->peer, id, -32601, "not supported");
        } else if (r < 0) {
            server_failed(s, "the server stopped");
        }
        scratch_end(scratch);
        if (r <= 0 || s->state == MCP_FAILED) break;
    }
    u64 now = os_now_ns();
    if (s->state == MCP_STARTING && now - s->started_ns > START_TIMEOUT_NS)
        server_failed(s, "the server did not answer");
    for (usize i = 0; i < s->calls.len; i++) {
        McpCall *c = &s->calls.items[i];
        if (c->done || now - c->started_ns < CALL_TIMEOUT_NS) continue;
        c->done = c->is_error = true;
        c->text = dup_str(S("the tool did not answer in time"));
    }
}

McpState mcp_state(const McpServer *s) {
    return s->state;
}
const char *mcp_name(const McpServer *s) {
    return s->name;
}
const char *mcp_error(const McpServer *s) {
    return s->error;
}
u32 mcp_tool_count(const McpServer *s) {
    return s->state == MCP_READY ? s->tool_count : 0;
}
const McpTool *mcp_tool(const McpServer *s, u32 index) {
    return &s->tools[index];
}

u64 mcp_call(McpServer *s, Str tool, Str arguments) {
    McpCall c = {.number = s->next_call++, .started_ns = os_now_ns()};
    if (s->state != MCP_READY) {
        c.done = c.is_error = true;
        c.text = dup_str(S("the server is not running"));
    } else {
        ByteBuf params = {0};
        JsonWriter w = json_writer(&params);
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, tool);
        json_key(&w, "arguments");
        json_write_raw(&w, arguments.len ? arguments : S("{}"));
        json_end_object(&w);
        c.id =
            rpc_peer_request(&s->peer, "tools/call", (Str){(const char *)params.items, params.len});
        array_free(&params);
    }
    array_push(&s->calls, c);
    return c.number;
}

bool mcp_result(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error) {
    for (usize i = 0; i < s->calls.len; i++) {
        McpCall *c = &s->calls.items[i];
        if (c->number != call) continue;
        if (!c->done) return false;
        *text = str_dup(arena, str_from_cstr(c->text ? c->text : ""));
        *is_error = c->is_error;
        free(c->text);
        array_remove(&s->calls, i);
        return true;
    }
    *text = S("no such call");
    *is_error = true;
    return true;
}

void mcp_stop(McpServer *s) {
    if (!s) return;
    rpc_peer_stop(&s->peer);
    for (u32 i = 0; i < s->tool_count; i++) mcp_tool_free(&s->tools[i]);
    for (usize i = 0; i < s->calls.len; i++) free(s->calls.items[i].text);
    array_free(&s->calls);
    free(s);
}
