#include "ai/mcp_apps.h"

#include "net/http_serve.h"
#include "net/oauth.h"

#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EVENTS_WAIT_NS 25000000000ull // a page asking for news is answered "nothing" after this
#define EVENTS_MAX 256                // waiting for a view, per app

typedef struct ViewEvent {
    u64 seq;
    char *json;
} ViewEvent;

typedef struct App {
    u32 number;
    const void *owner;
    McpServer *server;
    char *tool, *uri, *arguments;
    char token[48];
    char *result, *cancel; // once the call ended, one of them
    bool initialized;
    Array(ViewEvent) events;
    u64 next_seq;
} App;

typedef enum PendingKind { PENDING_RPC, PENDING_EVENTS, PENDING_VIEW } PendingKind;

// A page's request that is answered later.
typedef struct Pending {
    PendingKind kind;
    u32 client, app;
    u64 since_ns;
    // PENDING_RPC: the view's request, and what answers it.
    char *id;     // JSON
    u64 request;  // of the server, 0 while not asked
    u64 ask;      // waiting for the person's yes, 0 for none
    char *params; // kept while it waits
    // PENDING_EVENTS
    u64 after;
} Pending;

typedef struct Said {
    const void *owner;
    char *text;
} Said;

typedef Array(Said) SaidList;
typedef Array(char *) UrlList;

struct McpAppHost {
    HttpServer *serve;
    void (*wake)(void *user);
    void *user;
    char theme[8];
    Array(App) apps;
    u32 next_app;
    Array(Pending) pending;
    SaidList messages, contexts;
    Array(McpAppAsk) asks;
    u64 next_ask;
    UrlList links, opened;
};

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

McpAppHost *mcp_apps_new(void (*wake)(void *user), void *user) {
    McpAppHost *h = calloc(1, sizeof *h);
    ASSERT(h);
    h->wake = wake;
    h->user = user;
    h->next_app = 1;
    h->next_ask = 1;
    snprintf(h->theme, sizeof h->theme, "dark");
    return h;
}

void mcp_apps_set_theme(McpAppHost *h, const char *theme) {
    snprintf(h->theme, sizeof h->theme, "%s", !strcmp(theme, "light") ? "light" : "dark");
}

static void app_free(App *a) {
    free(a->tool);
    free(a->uri);
    free(a->arguments);
    free(a->result);
    free(a->cancel);
    for (usize i = 0; i < a->events.len; i++) free(a->events.items[i].json);
    array_free(&a->events);
}

static void pending_free(Pending *p) {
    free(p->id);
    free(p->params);
}

static App *app_numbered(McpAppHost *h, u32 number) {
    for (usize i = 0; i < h->apps.len; i++)
        if (h->apps.items[i].number == number) return &h->apps.items[i];
    return NULL;
}

static void respond(McpAppHost *h, u32 client, int status, const char *type, Str body) {
    http_serve_respond(h->serve, client, status, type, NULL, 0, body);
}

// Answers and forgets every request about app `number`.
static void drop_pending_of(McpAppHost *h, u32 number) {
    for (usize i = 0; i < h->pending.len;) {
        Pending *p = &h->pending.items[i];
        if (p->app != number) {
            i++;
            continue;
        }
        respond(h, p->client, 404, "text/plain", S("this app is closed\n"));
        pending_free(p);
        array_remove(&h->pending, i);
    }
}

static void close_app(McpAppHost *h, usize index) {
    App *a = &h->apps.items[index];
    drop_pending_of(h, a->number);
    app_free(a);
    array_remove(&h->apps, index);
}

void mcp_apps_free(McpAppHost *h) {
    if (!h) return;
    while (h->apps.len) close_app(h, 0);
    for (usize i = 0; i < h->pending.len; i++) pending_free(&h->pending.items[i]);
    array_free(&h->pending);
    array_free(&h->apps);
    http_serve_stop(h->serve);
    for (usize i = 0; i < h->messages.len; i++) free(h->messages.items[i].text);
    for (usize i = 0; i < h->contexts.len; i++) free(h->contexts.items[i].text);
    for (usize i = 0; i < h->links.len; i++) free(h->links.items[i]);
    for (usize i = 0; i < h->opened.len; i++) free(h->opened.items[i]);
    array_free(&h->messages);
    array_free(&h->contexts);
    array_free(&h->asks);
    array_free(&h->links);
    array_free(&h->opened);
    free(h);
}

u32 mcp_apps_count(const McpAppHost *h) {
    return (u32)h->apps.len;
}

Str mcp_apps_url(const McpAppHost *h, u32 number, Arena *arena) {
    App *a = app_numbered((McpAppHost *)h, number);
    if (!a || !h->serve) return S("");
    return str_fmt(arena, "http://127.0.0.1:%u/app/%s", http_serve_port(h->serve), a->token);
}

// A message for the view, sent once it asks.
static void to_view(App *a, Str json) {
    if (a->events.len >= EVENTS_MAX) return;
    ViewEvent e = {++a->next_seq, dup_str(json)};
    array_push(&a->events, e);
}

static void notify_view(App *a, const char *method, Str params) {
    ArenaMark scratch = scratch_begin(NULL);
    to_view(a, str_fmt(scratch.arena, "{\"jsonrpc\":\"2.0\",\"method\":\"%s\",\"params\":%.*s}",
                       method, STR_ARG(params)));
    scratch_end(scratch);
}

static void send_outcome(App *a) {
    if (a->result) {
        notify_view(a, "ui/notifications/tool-result", str_from_cstr(a->result));
    } else if (a->cancel) {
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        json_key(&w, "reason");
        json_write_str(&w, str_from_cstr(a->cancel));
        json_end_object(&w);
        notify_view(a, "ui/notifications/tool-cancelled", (Str){(const char *)out.items, out.len});
        array_free(&out);
    }
}

u32 mcp_apps_open(McpAppHost *h, const void *owner, McpServer *server, const McpTool *tool,
                  Str arguments, Arena *arena, Str *url) {
    *url = S("");
    if (!tool->ui_resource) return 0;
    if (!h->serve) h->serve = http_serve_start(0, h->wake, h->user);
    if (!h->serve) return 0;
    if (h->apps.len >= MCP_APPS_MAX) close_app(h, 0);
    App a = {.number = h->next_app++, .owner = owner, .server = server};
    a.tool = dup_str(str_from_cstr(tool->name));
    a.uri = dup_str(str_from_cstr(tool->ui_resource));
    // The arguments as an object, whatever the model wrote.
    const JsonValue *args = json_parse(arena, arguments, NULL);
    a.arguments = dup_str(args && args->type == JSON_OBJECT ? arguments : S("{}"));
    u8 random[24];
    os_random(random, sizeof random);
    snprintf(a.token, sizeof a.token, "%.*s",
             STR_ARG(oauth_base64url(arena, random, sizeof random)));
    array_push(&h->apps, a);
    // The page is asked for now: it is ready when the browser comes.
    Str html, meta, why;
    mcp_ui_resource(server, str_from_cstr(a.uri), arena, &html, &meta, &why);
    *url = mcp_apps_url(h, a.number, arena);
    array_push(&h->opened, dup_str(*url));
    return a.number;
}

void mcp_apps_result(McpAppHost *h, u32 number, Str raw, Str error) {
    App *a = app_numbered(h, number);
    if (!a || a->result || a->cancel) return;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = raw.len ? json_parse(scratch.arena, raw, NULL) : NULL;
    if (!error.len && v && v->type == JSON_OBJECT)
        a->result = dup_str(raw);
    else
        a->cancel = dup_str(error.len ? error : S("the call failed"));
    scratch_end(scratch);
    if (a->initialized) send_outcome(a);
}

// --- what a view asks ---------------------------------------------------------------------------

static void rpc_answer(McpAppHost *h, u32 client, Str id, Str result) {
    ArenaMark scratch = scratch_begin(NULL);
    Str body = str_fmt(scratch.arena, "{\"jsonrpc\":\"2.0\",\"id\":%.*s,\"result\":%.*s}",
                       STR_ARG(id), STR_ARG(result.len ? result : S("{}")));
    respond(h, client, 200, "application/json", body);
    scratch_end(scratch);
}

static void rpc_error(McpAppHost *h, u32 client, Str id, int code, Str message) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_raw(&w, id);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, code);
    json_key(&w, "message");
    json_write_str(&w, message);
    json_end_object(&w);
    json_end_object(&w);
    respond(h, client, 200, "application/json", (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static Str initialize_result(McpAppHost *h, App *a, const JsonValue *params, Arena *arena) {
    Str version = json_str(json_get(params, "protocolVersion"), S(MCP_APPS_PROTOCOL));
    if (!version.len || version.len > 32) version = S(MCP_APPS_PROTOCOL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "protocolVersion");
    json_write_str(&w, version);
    json_key(&w, "hostInfo");
    json_write_raw(&w, S("{\"name\":\"wye\",\"version\":\"0.9\"}"));
    json_key(&w, "hostCapabilities");
    json_write_raw(&w, S("{\"openLinks\":{},\"serverTools\":{},\"serverResources\":{},"
                         "\"logging\":{},\"message\":{},\"updateModelContext\":{}}"));
    json_key(&w, "hostContext");
    json_begin_object(&w);
    json_key(&w, "toolInfo");
    json_begin_object(&w);
    json_key(&w, "tool");
    json_begin_object(&w);
    json_key(&w, "name");
    json_write_str(&w, str_from_cstr(a->tool));
    json_end_object(&w);
    json_end_object(&w);
    json_key(&w, "theme");
    json_write_str(&w, str_from_cstr(h->theme));
    json_key(&w, "displayMode");
    json_write_str(&w, S("inline"));
    json_key(&w, "availableDisplayModes");
    json_write_raw(&w, S("[\"inline\"]"));
    json_key(&w, "platform");
    json_write_str(&w, S("desktop"));
    json_end_object(&w);
    json_end_object(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static void keep_said(SaidList *list, const void *owner, Str text, bool replace) {
    for (usize i = 0; replace && i < list->len; i++) {
        if (list->items[i].owner != owner) continue;
        free(list->items[i].text);
        list->items[i].text = dup_str(text);
        return;
    }
    if (list->len >= 64) return;
    Said s = {owner, dup_str(text)};
    array_push(list, s);
}

// The text of a ui/message or of ui/update-model-context: its text content, else the JSON of
// its structured content.
static Str said_text(const JsonValue *params, Arena *arena) {
    const JsonValue *content = json_get(params, "content");
    Str text = json_str(json_get(content, "text"), S(""));
    for (u32 i = 0; !text.len && content && content->type == JSON_ARRAY && i < content->item_count;
         i++)
        text = json_str(json_get(content->items[i], "text"), S(""));
    const JsonValue *structured = json_get(params, "structuredContent");
    if (!text.len && structured) {
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        json_write_value(&w, structured);
        text = str_dup(arena, (Str){(const char *)raw.items, raw.len});
        array_free(&raw);
    }
    return str_sub(text, 0, MIN(text.len, KB(64)));
}

static void ask_server(McpAppHost *h, Pending *p, App *a, const char *method) {
    p->request = mcp_request(a->server, method, str_from_cstr(p->params));
}

static void view_request(McpAppHost *h, App *a, u32 client, Str body) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *m = json_parse(scratch.arena, body, NULL);
    const JsonValue *id = json_get(m, "id"), *params = json_get(m, "params");
    Str method = json_str(json_get(m, "method"), S(""));
    Str id_text = S("null");
    if (id && (id->type == JSON_NUMBER || id->type == JSON_STRING)) {
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        json_write_value(&w, id);
        id_text = str_dup(scratch.arena, (Str){(const char *)raw.items, raw.len});
        array_free(&raw);
    }
    bool request = id && (id->type == JSON_NUMBER || id->type == JSON_STRING) && id_text.len <= 200;
    if (!m || m->type != JSON_OBJECT || !method.len) {
        respond(h, client, 400, "text/plain", S("not a JSON-RPC message\n"));
    } else if (!request) {
        // A notification: nothing is answered but that it arrived.
        if (str_eq(method, S("ui/notifications/initialized")) && !a->initialized) {
            a->initialized = true;
            ArenaMark s2 = scratch_begin(scratch.arena);
            notify_view(a, "ui/notifications/tool-input",
                        str_fmt(s2.arena, "{\"arguments\":%s}", a->arguments));
            scratch_end(s2);
            send_outcome(a);
        }
        respond(h, client, 204, NULL, S(""));
    } else if (str_eq(method, S("ui/initialize"))) {
        rpc_answer(h, client, id_text, initialize_result(h, a, params, scratch.arena));
    } else if (str_eq(method, S("ping"))) {
        rpc_answer(h, client, id_text, S("{}"));
    } else if (str_eq(method, S("ui/request-display-mode"))) {
        rpc_answer(h, client, id_text, S("{\"mode\":\"inline\"}"));
    } else if (str_eq(method, S("ui/open-link"))) {
        Str url = json_str(json_get(params, "url"), S(""));
        bool web = (str_starts_with(url, S("https://")) || str_starts_with(url, S("http://"))) &&
                   url.len < 4096;
        for (usize i = 0; i < url.len && web; i++) web = (u8)url.ptr[i] > ' ' && url.ptr[i] != 0x7f;
        if (!web) {
            rpc_error(h, client, id_text, -32602, S("only http and https addresses are opened"));
        } else {
            if (h->links.len < 16) array_push(&h->links, dup_str(url));
            rpc_answer(h, client, id_text, S("{}"));
        }
    } else if (str_eq(method, S("ui/message"))) {
        Str text = said_text(params, scratch.arena);
        if (!text.len) {
            rpc_error(h, client, id_text, -32602, S("the message has no text"));
        } else {
            keep_said(&h->messages, a->owner, text, false);
            rpc_answer(h, client, id_text, S("{}"));
        }
    } else if (str_eq(method, S("ui/update-model-context"))) {
        keep_said(&h->contexts, a->owner, said_text(params, scratch.arena), true);
        rpc_answer(h, client, id_text, S("{}"));
    } else if (str_eq(method, S("tools/call")) || str_eq(method, S("resources/read")) ||
               str_eq(method, S("tools/list"))) {
        Pending p = {.kind = PENDING_RPC,
                     .client = client,
                     .app = a->number,
                     .since_ns = os_now_ns(),
                     .id = dup_str(id_text)};
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        if (params && params->type == JSON_OBJECT)
            json_write_value(&w, params);
        else
            json_write_raw(&w, S("{}"));
        p.params = dup_str((Str){(const char *)raw.items, raw.len});
        array_free(&raw);
        const char *verb = str_eq(method, S("tools/call"))       ? "tools/call"
                           : str_eq(method, S("resources/read")) ? "resources/read"
                                                                 : "tools/list";
        if (str_eq(method, S("tools/call"))) {
            Str name = json_str(json_get(params, "name"), S(""));
            const McpTool *t = mcp_tool_named(a->server, name);
            // Only the same server's tools, and only those it lets views call.
            if (!t || !(t->visibility & MCP_VISIBLE_APP)) {
                rpc_error(h, client, id_text, -32602, S("this tool cannot be called from the app"));
                pending_free(&p);
                scratch_end(scratch);
                return;
            }
            if (t->permission == MCP_DENY) {
                rpc_error(h, client, id_text, -32000, S("the person does not allow this tool"));
                pending_free(&p);
                scratch_end(scratch);
                return;
            }
            if (t->permission == MCP_ASK) {
                McpAppAsk q = {.id = h->next_ask++};
                snprintf(q.server, sizeof q.server, "%s", mcp_name(a->server));
                snprintf(q.tool, sizeof q.tool, "%s", t->name);
                const JsonValue *args = json_get(params, "arguments");
                ByteBuf shown = {0};
                JsonWriter sw = json_writer(&shown);
                if (args) json_write_value(&sw, args);
                usize n = MIN(shown.len, sizeof q.arguments - 1);
                if (n) memcpy(q.arguments, shown.items, n);
                q.arguments[n] = 0;
                array_free(&shown);
                p.ask = q.id;
                array_push(&h->asks, q);
                array_push(&h->pending, p);
                scratch_end(scratch);
                return;
            }
        }
        ask_server(h, &p, a, verb);
        array_push(&h->pending, p);
    } else {
        rpc_error(h, client, id_text, -32601, S("not supported by this host"));
    }
    scratch_end(scratch);
}

// --- the pages ----------------------------------------------------------------------------------

static Str html_escape(Arena *arena, Str s) {
    Str out = S("");
    usize start = 0;
    for (usize i = 0; i <= s.len; i++) {
        const char *rep = NULL;
        if (i < s.len) {
            char c = s.ptr[i];
            rep = c == '<'    ? "&lt;"
                  : c == '>'  ? "&gt;"
                  : c == '&'  ? "&amp;"
                  : c == '"'  ? "&quot;"
                  : c == '\'' ? "&#39;"
                              : NULL;
        }
        if (i == s.len || rep) {
            out = str_fmt(arena, "%.*s%.*s%s", STR_ARG(out), (int)(i - start), s.ptr + start,
                          rep ? rep : "");
            start = i + 1;
        }
    }
    return out;
}

static void host_page(McpAppHost *h, App *a, u32 client) {
    ArenaMark scratch = scratch_begin(NULL);
    u16 port = http_serve_port(h->serve);
    bool dark = !strcmp(h->theme, "dark");
    Str title = html_escape(
        scratch.arena, str_fmt(scratch.arena, "%s \xe2\x80\x94 %s", a->tool, mcp_name(a->server)));
    Str page = str_fmt(
        scratch.arena,
        "<!doctype html><html><head><meta charset=utf-8><title>%.*s</title><style>"
        "body{margin:0;font:13px -apple-system,system-ui,sans-serif;background:%s;color:%s}"
        "header{padding:8px 12px;border-bottom:1px solid #8884;opacity:.8}"
        "iframe{display:block;width:100%%;height:600px;border:0}</style></head><body>"
        "<header>%.*s \xc2\xb7 Wye</header>"
        "<iframe id=v sandbox=\"allow-scripts allow-same-origin allow-forms\" "
        "src=\"http://localhost:%u/view/%s\"></iframe><script>\n"
        "const T='%s',V='http://localhost:%u',f=document.getElementById('v');\n"
        "const wait=ms=>new Promise(z=>setTimeout(z,ms));\n"
        "window.addEventListener('message',async e=>{\n"
        " if(e.source!==f.contentWindow||e.origin!==V)return;\n"
        " const m=e.data;if(!m||typeof m!=='object'||m.jsonrpc!=='2.0')return;\n"
        " if(m.method==='ui/notifications/size-changed'&&m.params&&m.params.height>0)\n"
        "  f.style.height=Math.min(Math.ceil(m.params.height),20000)+'px';\n"
        " try{const r=await fetch('/rpc/'+T,{method:'POST',headers:{'Content-Type':"
        "'application/json'},body:JSON.stringify(m)});\n"
        "  if(r.status===200)f.contentWindow.postMessage(await r.json(),V);}catch(_){}\n"
        "});\n"
        "(async()=>{let after=0;for(;;){try{const r=await fetch('/events/'+T+'?after='+after);\n"
        " if(r.status===404){document.body.insertAdjacentHTML('beforeend',"
        "'<p style=\"padding:12px\">This app was closed in Wye.</p>');return;}\n"
        " if(r.status!==200){await wait(1000);continue;}\n"
        " for(const x of await r.json()){after=x.seq;f.contentWindow.postMessage(x.message,V);}\n"
        "}catch(_){await wait(1000);}}})();\n"
        "</script></body></html>",
        STR_ARG(title), dark ? "#1e1e1e" : "#ffffff", dark ? "#d4d4d4" : "#1e1e1e", STR_ARG(title),
        port, a->token, a->token, port);
    respond(h, client, 200, "text/html; charset=utf-8", page);
    scratch_end(scratch);
}

// A domain a view declares: a scheme, a host that may begin with "*.", a port; nothing that
// could end the directive or add another.
static bool domain_ok(Str d) {
    if (!(str_starts_with(d, S("https://")) || str_starts_with(d, S("http://")) ||
          str_starts_with(d, S("wss://")) || str_starts_with(d, S("ws://"))) ||
        d.len > 253)
        return false;
    usize at = str_find(d, S("://")) + 3;
    if (at >= d.len) return false;
    for (usize i = at; i < d.len; i++) {
        char c = d.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '-' || c == ':' || (c == '*' && i == at);
        if (!ok) return false;
    }
    return true;
}

static Str domains(Arena *arena, const JsonValue *list) {
    Str out = S("");
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count && i < 32; i++) {
        Str d = json_str(list->items[i], S(""));
        if (domain_ok(d)) out = str_fmt(arena, "%.*s %.*s", STR_ARG(out), STR_ARG(d));
    }
    return out;
}

Str mcp_apps_csp(Arena *arena, Str meta) {
    const JsonValue *v = json_parse(arena, meta, NULL);
    const JsonValue *csp = json_get(v, "csp");
    Str res = domains(arena, json_get(csp, "resourceDomains"));
    Str connect = domains(arena, json_get(csp, "connectDomains"));
    Str frame = domains(arena, json_get(csp, "frameDomains"));
    Str base = domains(arena, json_get(csp, "baseUriDomains"));
    return str_fmt(arena,
                   "default-src 'none'; script-src 'self' 'unsafe-inline'%.*s; "
                   "style-src 'self' 'unsafe-inline'%.*s; img-src 'self' data:%.*s; "
                   "font-src 'self'%.*s; media-src 'self' data:%.*s; connect-src%.*s; "
                   "frame-src%.*s; base-uri%.*s; object-src 'none'",
                   STR_ARG(res), STR_ARG(res), STR_ARG(res), STR_ARG(res), STR_ARG(res),
                   STR_ARG(connect.len ? connect : S(" 'none'")),
                   STR_ARG(frame.len ? frame : S(" 'none'")),
                   STR_ARG(base.len ? base : S(" 'self'")));
}

// The view's page, once the server has given it; false while it is being read.
static bool view_page(McpAppHost *h, App *a, u32 client) {
    ArenaMark scratch = scratch_begin(NULL);
    Str html, meta, why;
    bool ready =
        mcp_ui_resource(a->server, str_from_cstr(a->uri), scratch.arena, &html, &meta, &why);
    if (!ready && !why.len) {
        scratch_end(scratch);
        return false;
    }
    if (!ready) {
        respond(h, client, 200, "text/html; charset=utf-8",
                str_fmt(scratch.arena, "<!doctype html><meta charset=utf-8><p>%.*s</p>",
                        STR_ARG(html_escape(scratch.arena, why))));
    } else {
        HttpHeader headers[2] = {{S("Content-Security-Policy"), mcp_apps_csp(scratch.arena, meta)},
                                 {S("X-Content-Type-Options"), S("nosniff")}};
        http_serve_respond(h->serve, client, 200, "text/html; charset=utf-8", headers, 2, html);
    }
    scratch_end(scratch);
    return true;
}

// The news for a page that asked, as [{"seq":N,"message":{...}}]; false when there is none yet.
static bool answer_events(McpAppHost *h, App *a, u32 client, u64 after) {
    ByteBuf out = {0};
    array_push(&out, '[');
    u32 n = 0;
    for (usize i = 0; i < a->events.len; i++) {
        ViewEvent *e = &a->events.items[i];
        if (e->seq <= after) continue;
        char head[48];
        int len = snprintf(head, sizeof head, "%s{\"seq\":%llu,\"message\":", n ? "," : "",
                           (unsigned long long)e->seq);
        array_append(&out, (const u8 *)head, (usize)len);
        array_append(&out, (const u8 *)e->json, strlen(e->json));
        array_push(&out, '}');
        n++;
    }
    array_push(&out, ']');
    if (n) respond(h, client, 200, "application/json", (Str){(const char *)out.items, out.len});
    array_free(&out);
    // What the page has seen is not kept.
    for (usize i = 0; i < a->events.len;) {
        if (a->events.items[i].seq > after) {
            i++;
            continue;
        }
        free(a->events.items[i].json);
        array_remove(&a->events, i);
    }
    return n > 0;
}

static App *app_of_token(McpAppHost *h, Str token) {
    for (usize i = 0; i < h->apps.len; i++)
        if (str_eq(str_from_cstr(h->apps.items[i].token), token)) return &h->apps.items[i];
    return NULL;
}

static void on_request(McpAppHost *h, const HttpServeRequest *r) {
    ArenaMark scratch = scratch_begin(NULL);
    u16 port = http_serve_port(h->serve);
    Str host = S("");
    http_serve_header(r, "host", &host);
    Str here = str_fmt(scratch.arena, "127.0.0.1:%u", port);
    Str view_host = str_fmt(scratch.arena, "localhost:%u", port);
    Str kinds[] = {S("/app/"), S("/view/"), S("/rpc/"), S("/events/")};
    int kind = -1;
    Str token = S("");
    for (int i = 0; i < 4 && kind < 0; i++)
        if (str_starts_with(r->path, kinds[i])) {
            kind = i;
            token = str_sub(r->path, kinds[i].len, r->path.len);
        }
    App *a = kind >= 0 ? app_of_token(h, token) : NULL;
    // Each page on its own origin, and nothing for an address that is not one of them.
    bool right_host = kind == 1 ? str_eq(host, view_host) : str_eq(host, here);
    Str origin = S("");
    bool has_origin = http_serve_header(r, "origin", &origin);
    if (!a || !right_host) {
        respond(h, r->client, 404, "text/plain", S("not here\n"));
    } else if (kind == 0 && str_eq(r->method, S("GET"))) {
        host_page(h, a, r->client);
    } else if (kind == 1 && str_eq(r->method, S("GET"))) {
        if (!view_page(h, a, r->client)) {
            Pending p = {.kind = PENDING_VIEW,
                         .client = r->client,
                         .app = a->number,
                         .since_ns = os_now_ns()};
            array_push(&h->pending, p);
        }
    } else if (kind == 2 && has_origin &&
               !str_eq(origin, str_fmt(scratch.arena, "http://%.*s", STR_ARG(here)))) {
        // Another site's page posting to this one.
        respond(h, r->client, 403, "text/plain", S("not from this app's page\n"));
    } else if (kind == 2 && str_eq(r->method, S("POST"))) {
        view_request(h, a, r->client, r->body);
    } else if (kind == 3 && str_eq(r->method, S("GET"))) {
        Str after_text = S("0");
        http_form_value(r->query, "after", scratch.arena, &after_text);
        u64 after = 0;
        for (usize i = 0; i < after_text.len && i < 18; i++)
            if (after_text.ptr[i] >= '0' && after_text.ptr[i] <= '9')
                after = after * 10 + (u64)(after_text.ptr[i] - '0');
        if (!answer_events(h, a, r->client, after)) {
            Pending p = {.kind = PENDING_EVENTS,
                         .client = r->client,
                         .app = a->number,
                         .since_ns = os_now_ns(),
                         .after = after};
            array_push(&h->pending, p);
        }
    } else {
        respond(h, r->client, 405, "text/plain", S("not allowed\n"));
    }
    scratch_end(scratch);
}

// A request waiting on the server, the person, the page or news: moved on where it can be.
// True when it is answered and can go.
static bool move_on(McpAppHost *h, Pending *p) {
    App *a = app_numbered(h, p->app);
    if (!a || !http_serve_alive(h->serve, p->client)) return true;
    if (p->kind == PENDING_VIEW) return view_page(h, a, p->client);
    if (p->kind == PENDING_EVENTS) {
        if (answer_events(h, a, p->client, p->after)) return true;
        if (os_now_ns() - p->since_ns < EVENTS_WAIT_NS) return false;
        respond(h, p->client, 200, "application/json", S("[]"));
        return true;
    }
    if (p->ask || !p->request) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str result, error;
    bool over = mcp_response(a->server, p->request, scratch.arena, &result, &error);
    if (over && error.len)
        rpc_error(h, p->client, str_from_cstr(p->id), -32000, error);
    else if (over)
        rpc_answer(h, p->client, str_from_cstr(p->id), result);
    scratch_end(scratch);
    return over;
}

void mcp_apps_poll(McpAppHost *h) {
    if (!h->serve) return;
    ArenaMark scratch = scratch_begin(NULL);
    HttpServeRequest *reqs;
    u32 n = http_serve_poll(h->serve, scratch.arena, &reqs);
    for (u32 i = 0; i < n; i++) on_request(h, &reqs[i]);
    scratch_end(scratch);
    for (usize i = 0; i < h->pending.len;) {
        if (!move_on(h, &h->pending.items[i])) {
            i++;
            continue;
        }
        pending_free(&h->pending.items[i]);
        array_remove(&h->pending, i);
    }
}

bool mcp_apps_take_message(McpAppHost *h, const void *owner, Arena *arena, Str *text) {
    for (usize i = 0; i < h->messages.len; i++) {
        if (h->messages.items[i].owner != owner) continue;
        *text = str_dup(arena, str_from_cstr(h->messages.items[i].text));
        free(h->messages.items[i].text);
        array_remove(&h->messages, i);
        return true;
    }
    return false;
}

Str mcp_apps_take_context(McpAppHost *h, const void *owner, Arena *arena) {
    for (usize i = 0; i < h->contexts.len; i++) {
        if (h->contexts.items[i].owner != owner) continue;
        Str text = str_dup(arena, str_from_cstr(h->contexts.items[i].text));
        free(h->contexts.items[i].text);
        array_remove(&h->contexts, i);
        return text;
    }
    return S("");
}

bool mcp_apps_next_ask(McpAppHost *h, McpAppAsk *out) {
    if (!h->asks.len) return false;
    *out = h->asks.items[0];
    return true;
}

void mcp_apps_answer(McpAppHost *h, u64 ask, bool allow) {
    for (usize i = 0; i < h->asks.len; i++)
        if (h->asks.items[i].id == ask) {
            array_remove(&h->asks, i);
            break;
        }
    for (usize i = 0; i < h->pending.len; i++) {
        Pending *p = &h->pending.items[i];
        if (p->ask != ask) continue;
        p->ask = 0;
        App *a = app_numbered(h, p->app);
        if (allow && a) {
            ask_server(h, p, a, "tools/call");
        } else {
            rpc_error(h, p->client, str_from_cstr(p->id), -32000,
                      S("the person declined this call"));
            pending_free(p);
            array_remove(&h->pending, i);
        }
        return;
    }
}

static bool take_first(UrlList *list, char *out, usize cap) {
    if (!list->len) return false;
    snprintf(out, cap, "%s", list->items[0]);
    free(list->items[0]);
    array_remove(list, 0);
    return true;
}

bool mcp_apps_next_link(McpAppHost *h, char *url, usize cap) {
    return take_first(&h->links, url, cap);
}

bool mcp_apps_next_opened(McpAppHost *h, char *url, usize cap) {
    return take_first(&h->opened, url, cap);
}

static void forget(McpAppHost *h, const void *owner, const McpServer *server) {
    for (usize i = 0; i < h->apps.len;) {
        App *a = &h->apps.items[i];
        if ((owner && a->owner == owner) || (server && a->server == server)) {
            for (usize k = 0; k < h->asks.len;) {
                bool mine = false;
                for (usize j = 0; j < h->pending.len && !mine; j++)
                    mine = h->pending.items[j].ask == h->asks.items[k].id &&
                           h->pending.items[j].app == a->number;
                if (mine)
                    array_remove(&h->asks, k);
                else
                    k++;
            }
            close_app(h, i);
        } else {
            i++;
        }
    }
    for (usize i = 0; owner && i < h->messages.len;) {
        if (h->messages.items[i].owner == owner) {
            free(h->messages.items[i].text);
            array_remove(&h->messages, i);
        } else {
            i++;
        }
    }
    for (usize i = 0; owner && i < h->contexts.len;) {
        if (h->contexts.items[i].owner == owner) {
            free(h->contexts.items[i].text);
            array_remove(&h->contexts, i);
        } else {
            i++;
        }
    }
}

void mcp_apps_forget_owner(McpAppHost *h, const void *owner) {
    forget(h, owner, NULL);
}

void mcp_apps_forget_server(McpAppHost *h, const McpServer *server) {
    forget(h, NULL, server);
}
