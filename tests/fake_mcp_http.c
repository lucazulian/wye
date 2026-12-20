// An MCP server at an address, for the tests: the Streamable HTTP transport, with an OAuth
// authorization server of its own on the same port.
//
//   fake_mcp_http [--auth] [--no-registration] [--sse] [--scope-up] [--expire]
//
// It prints "PORT n" and serves until its stdin closes. The endpoint is /mcp. Initialization
// gives a session (MCP-Session-Id); a request with another one is answered 404, as a server
// that ended it does.
//
// Tools: "echo" (says its text back), "secret" (a tool the tests deny or allow), "look" (read
// only, annotations.readOnlyHint, and for the model alone), "show" (an MCP App:
// _meta.ui.resourceUri "ui://fake/show", for the model and the app), "app_only" (for the app
// alone), "forget" (the server forgets the session; the next request is answered 404).
// resources/read gives the view of ui://fake/show. With --sse, the answers to tools/call come as a
// stream of events, after a ping of the server.
//
// With --auth, /mcp wants "Authorization: Bearer" with a token the server gave; without one it
// answers 401 with a challenge that names its metadata
// (/.well-known/oauth-protected-resource/mcp). The authorization server has the metadata of
// RFC 8414 (/.well-known/oauth-authorization-server), registration (/register, not with
// --no-registration), /authorize, which sends the browser back to the redirect at once with a
// code, and /token, which checks PKCE and the resource, and renews with the refresh token. With
// --expire, the first token it gives is good for one request. With --scope-up, "secret" needs the
// scope "admin" and is answered 403 insufficient_scope until the token has it. /stats says what
// was asked, as JSON.
#include "net/http_serve.h"
#include "net/oauth.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"
#include "platform/os.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct Code {
    char code[32], challenge[64], resource[256], scope[128];
} Code;

static struct {
    HttpServer *server;
    u16 port;
    bool auth, registration, sse, scope_up, expire;
    char session[32];
    u32 sessions;
    Code codes[16];
    u32 code_count;
    char tokens[16][32];
    char token_scopes[16][128];
    u32 token_count;
    u32 initializes, registrations, token_requests, refreshes, deletes, calls, unauthorized;
    char last_resource[256];
} g;

static const char *const k_tools =
    "{\"tools\":["
    "{\"name\":\"echo\",\"description\":\"Says it back.\",\"inputSchema\":{\"type\":\"object\","
    "\"properties\":{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"]}},"
    "{\"name\":\"secret\",\"description\":\"A secret.\",\"inputSchema\":{\"type\":\"object\"}},"
    "{\"name\":\"look\",\"description\":\"Looks only.\",\"inputSchema\":{\"type\":\"object\"},"
    "\"annotations\":{\"readOnlyHint\":true},\"_meta\":{\"ui\":{\"visibility\":[\"model\"]}}},"
    "{\"name\":\"show\",\"description\":\"Shows a picture.\\nIn a view.\",\"inputSchema\":"
    "{\"type\":\"object\",\"properties\":{\"what\":{\"type\":\"string\"}}},"
    "\"_meta\":{\"ui\":{\"resourceUri\":\"ui://fake/show\",\"visibility\":[\"model\",\"app\"]}}},"
    "{\"name\":\"app_only\",\"description\":\"For the view.\",\"inputSchema\":{\"type\":"
    "\"object\"},\"_meta\":{\"ui\":{\"resourceUri\":\"ui://fake/show\",\"visibility\":"
    "[\"app\"]}}},"
    "{\"name\":\"forget\",\"description\":\"Forgets the session.\",\"inputSchema\":{\"type\":"
    "\"object\"}}]}";

static const char *const k_view = "<!doctype html><html><body><p id=\"v\">fake view</p>"
                                  "<script>/* the view */</script></body></html>";

static Str buf_str(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static bool contains(Str s, Str part) {
    return str_find(s, part) < s.len;
}

// A JSON value written out, in arena.
static Str json_text(Arena *arena, const JsonValue *v) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_write_value(&w, v);
    Str s = str_dup(arena, buf_str(&out));
    array_free(&out);
    return s;
}

static void answer(u32 client, int status, const char *type, Str body) {
    http_serve_respond(g.server, client, status, type, NULL, 0, body);
}

static void answer_json(u32 client, int status, Arena *arena, const char *fmt, Str a, Str b) {
    answer(client, status, "application/json", str_fmt(arena, fmt, STR_ARG(a), STR_ARG(b)));
}

static Str origin(Arena *arena) {
    return str_fmt(arena, "http://127.0.0.1:%u", g.port);
}

static Str result_message(Arena *arena, const JsonValue *id, Str result) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, result);
    json_end_object(&w);
    Str s = str_dup(arena, buf_str(&out));
    array_free(&out);
    return s;
}

static Str text_result(Arena *arena, Str text) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "content");
    json_begin_array(&w);
    json_begin_object(&w);
    json_key(&w, "type");
    json_write_str(&w, S("text"));
    json_key(&w, "text");
    json_write_str(&w, text);
    json_end_object(&w);
    json_end_array(&w);
    json_end_object(&w);
    Str s = str_dup(arena, buf_str(&out));
    array_free(&out);
    return s;
}

// The token of a request, its number in g.tokens, or -1.
static int token_of(const HttpServeRequest *r) {
    Str value;
    if (!http_serve_header(r, "Authorization", &value) || !str_starts_with(value, S("Bearer ")))
        return -1;
    Str token = str_sub(value, 7, value.len);
    for (u32 i = 0; i < g.token_count; i++)
        if (str_eq(token, str_from_cstr(g.tokens[i]))) return (int)i;
    return -1;
}

static void unauthorized(u32 client, Arena *arena, const char *error, const char *scope) {
    g.unauthorized++;
    Str challenge = str_fmt(arena,
                            "Bearer error=\"%s\", resource_metadata=\"%.*s/.well-known/"
                            "oauth-protected-resource/mcp\", scope=\"%s\"",
                            error, STR_ARG(origin(arena)), scope);
    HttpHeader h = {S("WWW-Authenticate"), challenge};
    http_serve_respond(g.server, client, !strcmp(error, "insufficient_scope") ? 403 : 401,
                       "application/json", &h, 1, S("{\"error\":\"unauthorized\"}"));
}

static void tool_call(u32 client, Arena *arena, const JsonValue *id, const JsonValue *params,
                      int token) {
    g.calls++;
    Str name = json_str(json_get(params, "name"), S(""));
    const JsonValue *args = json_get(params, "arguments");
    Str result;
    if (str_eq(name, S("echo"))) {
        result = text_result(
            arena, str_fmt(arena, "echo: %.*s", STR_ARG(json_str(json_get(args, "text"), S("")))));
    } else if (str_eq(name, S("secret"))) {
        if (g.scope_up && (token < 0 || !strstr(g.token_scopes[token], "admin"))) {
            unauthorized(client, arena, "insufficient_scope", "tools admin");
            return;
        }
        result = text_result(arena, S("the secret is 42"));
    } else if (str_eq(name, S("look"))) {
        result = text_result(arena, S("looked"));
    } else if (str_eq(name, S("show")) || str_eq(name, S("app_only"))) {
        result = S("{\"content\":[{\"type\":\"text\",\"text\":\"shown\"}],"
                   "\"structuredContent\":{\"shown\":true}}");
    } else if (str_eq(name, S("forget"))) {
        g.session[0] = 0;
        result = text_result(arena, S("forgotten"));
    } else {
        answer_json(client, 200, arena,
                    "{\"jsonrpc\":\"2.0\",\"id\":%.*s,\"error\":{\"code\":-32602,\"message\":"
                    "\"unknown tool%.*s\"}}",
                    json_text(arena, id), S(""));
        return;
    }
    Str message = result_message(arena, id, result);
    if (!g.sse) {
        answer(client, 200, "application/json", message);
        return;
    }
    Str stream = str_fmt(arena,
                         ": a comment\n\nid: 7\nevent: message\ndata: {\"jsonrpc\":\"2.0\","
                         "\"id\":\"srv-1\",\"method\":\"ping\"}\n\nevent: message\ndata: %.*s\n\n",
                         STR_ARG(message));
    answer(client, 200, "text/event-stream", stream);
}

static void mcp_endpoint(const HttpServeRequest *r, Arena *arena) {
    int token = token_of(r);
    if (g.auth && token < 0) {
        unauthorized(r->client, arena, "invalid_token", "tools");
        return;
    }
    if (g.auth && token >= 0 && !strcmp(g.tokens[token], "expire")) {
        // Good once.
        snprintf(g.tokens[token], sizeof g.tokens[token], "spent");
    }
    if (str_eq(r->method, S("GET"))) {
        answer(r->client, 405, "text/plain", S("no stream here"));
        return;
    }
    Str session = S("");
    http_serve_header(r, "Mcp-Session-Id", &session);
    if (str_eq(r->method, S("DELETE"))) {
        g.deletes++;
        if (str_eq(session, str_from_cstr(g.session))) g.session[0] = 0;
        answer(r->client, 200, "text/plain", S(""));
        return;
    }
    Str accept = S("");
    http_serve_header(r, "Accept", &accept);
    if (!contains(accept, S("application/json")) || !contains(accept, S("text/event-stream"))) {
        answer(r->client, 406, "text/plain", S("Accept must name both types"));
        return;
    }
    const JsonValue *msg = json_parse(arena, r->body, NULL);
    if (!msg || msg->type != JSON_OBJECT) {
        answer(r->client, 400, "text/plain", S("not a JSON-RPC message"));
        return;
    }
    Str method = json_str(json_get(msg, "method"), S(""));
    const JsonValue *id = json_get(msg, "id"), *params = json_get(msg, "params");
    if (str_eq(method, S("initialize"))) {
        g.initializes++;
        snprintf(g.session, sizeof g.session, "session-%u", ++g.sessions);
        HttpHeader h = {S("Mcp-Session-Id"), str_from_cstr(g.session)};
        const JsonValue *apps =
            json_get(json_path(params, "capabilities.extensions"), "io.modelcontextprotocol/ui");
        Str result = str_fmt(arena,
                             "{\"protocolVersion\":\"2025-11-25\",\"capabilities\":{\"tools\":{"
                             "\"listChanged\":true},\"resources\":{}},\"serverInfo\":{\"name\":"
                             "\"fake-http\",\"version\":\"1\"},\"instructions\":\"%s\"}",
                             apps ? "apps" : "no apps");
        http_serve_respond(g.server, r->client, 200, "application/json", &h, 1,
                           result_message(arena, id, result));
        return;
    }
    if (!g.session[0] || !str_eq(session, str_from_cstr(g.session))) {
        answer(r->client, session.len ? 404 : 400, "text/plain", S("no such session"));
        return;
    }
    Str version = S("");
    http_serve_header(r, "MCP-Protocol-Version", &version);
    if (!str_eq(version, S("2025-11-25"))) {
        answer(r->client, 400, "text/plain", S("MCP-Protocol-Version is missing"));
        return;
    }
    if (!id) { // a notification, or a response to a request of the server
        answer(r->client, 202, "text/plain", S(""));
        return;
    }
    if (str_eq(method, S("tools/list"))) {
        answer(r->client, 200, "application/json",
               result_message(arena, id, str_from_cstr(k_tools)));
    } else if (str_eq(method, S("tools/call"))) {
        tool_call(r->client, arena, id, params, token);
    } else if (str_eq(method, S("resources/read"))) {
        Str uri = json_str(json_get(params, "uri"), S(""));
        if (!str_eq(uri, S("ui://fake/show"))) {
            answer_json(r->client, 200, arena,
                        "{\"jsonrpc\":\"2.0\",\"id\":%.*s,\"error\":{\"code\":-32002,"
                        "\"message\":\"no such resource%.*s\"}}",
                        json_text(arena, id), S(""));
            return;
        }
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        json_key(&w, "contents");
        json_begin_array(&w);
        json_begin_object(&w);
        json_key(&w, "uri");
        json_write_str(&w, uri);
        json_key(&w, "mimeType");
        json_write_str(&w, S("text/html;profile=mcp-app"));
        json_key(&w, "text");
        json_write_str(&w, str_from_cstr(k_view));
        json_key(&w, "_meta");
        json_write_raw(&w, S("{\"ui\":{\"csp\":{\"connectDomains\":[\"https://api.example.com\"],"
                             "\"resourceDomains\":[\"https://cdn.example.com\"]}}}"));
        json_end_object(&w);
        json_end_array(&w);
        json_end_object(&w);
        answer(r->client, 200, "application/json", result_message(arena, id, buf_str(&out)));
        array_free(&out);
    } else if (str_eq(method, S("ping"))) {
        answer(r->client, 200, "application/json", result_message(arena, id, S("{}")));
    } else {
        answer_json(r->client, 200, arena,
                    "{\"jsonrpc\":\"2.0\",\"id\":%.*s,\"error\":{\"code\":-32601,\"message\":"
                    "\"no such method%.*s\"}}",
                    json_text(arena, id), S(""));
    }
}

static Str form(const HttpServeRequest *r, const char *name, Arena *arena) {
    Str v = S("");
    http_form_value(str_eq(r->method, S("POST")) ? r->body : r->query, name, arena, &v);
    return v;
}

static void give_token(u32 client, Arena *arena, const char *access, Str scope) {
    if (g.token_count == ARRAY_LEN(g.tokens)) g.token_count = 0;
    snprintf(g.tokens[g.token_count], sizeof g.tokens[0], "%s", access);
    snprintf(g.token_scopes[g.token_count], sizeof g.token_scopes[0], "%.*s",
             (int)MIN(scope.len, 127), scope.ptr);
    g.token_count++;
    answer(client, 200, "application/json",
           str_fmt(arena,
                   "{\"access_token\":\"%s\",\"token_type\":\"Bearer\",\"expires_in\":3600,"
                   "\"refresh_token\":\"refresh-%s\",\"scope\":\"%.*s\"}",
                   access, access, STR_ARG(scope)));
}

static void token_endpoint(const HttpServeRequest *r, Arena *arena) {
    g.token_requests++;
    Str grant = form(r, "grant_type", arena), resource = form(r, "resource", arena);
    snprintf(g.last_resource, sizeof g.last_resource, "%.*s", (int)MIN(resource.len, 255),
             resource.ptr);
    Str want = str_fmt(arena, "%.*s/mcp", STR_ARG(origin(arena)));
    if (!str_eq(resource, want)) {
        answer(r->client, 400, "application/json",
               S("{\"error\":\"invalid_target\",\"error_description\":\"the resource\"}"));
        return;
    }
    if (str_eq(grant, S("refresh_token"))) {
        g.refreshes++;
        Str refresh = form(r, "refresh_token", arena);
        if (!str_starts_with(refresh, S("refresh-"))) {
            answer(r->client, 400, "application/json", S("{\"error\":\"invalid_grant\"}"));
            return;
        }
        give_token(r->client, arena, str_cstr(arena, str_fmt(arena, "renewed-%u", g.refreshes)),
                   S("tools"));
        return;
    }
    Str code = form(r, "code", arena), verifier = form(r, "code_verifier", arena);
    for (u32 i = 0; i < g.code_count; i++) {
        Code *c = &g.codes[i];
        if (!str_eq(code, str_from_cstr(c->code))) continue;
        char challenge[44];
        oauth_pkce_challenge(verifier, challenge);
        if (strcmp(challenge, c->challenge) != 0) break;
        c->code[0] = 0; // once
        Str scope = str_from_cstr(c->scope);
        bool expire = g.expire;
        g.expire = false;
        give_token(r->client, arena,
                   expire ? "expire"
                          : str_cstr(arena, str_fmt(arena, "token-%u", g.token_requests)),
                   scope);
        return;
    }
    answer(r->client, 400, "application/json", S("{\"error\":\"invalid_grant\"}"));
}

static void authorize(const HttpServeRequest *r, Arena *arena) {
    Str redirect = form(r, "redirect_uri", arena), state = form(r, "state", arena);
    Str method = form(r, "code_challenge_method", arena);
    if (!str_eq(form(r, "response_type", arena), S("code")) || !str_eq(method, S("S256")) ||
        !str_starts_with(redirect, S("http://127.0.0.1:"))) {
        answer(r->client, 400, "text/plain", S("a bad authorization request"));
        return;
    }
    Code *c = &g.codes[g.code_count++ % ARRAY_LEN(g.codes)];
    snprintf(c->code, sizeof c->code, "code-%u", g.code_count);
    Str challenge = form(r, "code_challenge", arena), scope = form(r, "scope", arena);
    snprintf(c->challenge, sizeof c->challenge, "%.*s", (int)MIN(challenge.len, 63), challenge.ptr);
    snprintf(c->scope, sizeof c->scope, "%.*s", (int)MIN(scope.len, 127), scope.ptr);
    Str location = str_fmt(arena, "%.*s?code=%s&state=%.*s", STR_ARG(redirect), c->code,
                           STR_ARG(http_form_encode(arena, state)));
    HttpHeader h = {S("Location"), location};
    http_serve_respond(g.server, r->client, 302, "text/plain", &h, 1, S(""));
}

static void serve(const HttpServeRequest *r, Arena *arena) {
    Str o = origin(arena);
    if (str_eq(r->path, S("/mcp"))) {
        mcp_endpoint(r, arena);
    } else if (str_eq(r->path, S("/.well-known/oauth-protected-resource/mcp"))) {
        answer_json(r->client, 200, arena,
                    "{\"resource\":\"%.*s/mcp\",\"authorization_servers\":[\"%.*s\"],"
                    "\"scopes_supported\":[\"tools\"]}",
                    o, o);
    } else if (str_eq(r->path, S("/.well-known/oauth-authorization-server"))) {
        Str registration =
            g.registration
                ? str_fmt(arena, ",\"registration_endpoint\":\"%.*s/register\"", STR_ARG(o))
                : S("");
        answer(r->client, 200, "application/json",
               str_fmt(arena,
                       "{\"issuer\":\"%.*s\",\"authorization_endpoint\":\"%.*s/authorize\","
                       "\"token_endpoint\":\"%.*s/token\",\"code_challenge_methods_supported\":"
                       "[\"S256\"]%.*s}",
                       STR_ARG(o), STR_ARG(o), STR_ARG(o), STR_ARG(registration)));
    } else if (str_eq(r->path, S("/register")) && g.registration) {
        g.registrations++;
        const JsonValue *v = json_parse(arena, r->body, NULL);
        if (!json_get(v, "redirect_uris")) {
            answer(r->client, 400, "application/json",
                   S("{\"error\":\"invalid_client_metadata\"}"));
            return;
        }
        answer(r->client, 201, "application/json",
               S("{\"client_id\":\"fake-client\",\"token_endpoint_auth_method\":\"none\"}"));
    } else if (str_eq(r->path, S("/authorize"))) {
        authorize(r, arena);
    } else if (str_eq(r->path, S("/token")) && str_eq(r->method, S("POST"))) {
        token_endpoint(r, arena);
    } else if (str_eq(r->path, S("/stats"))) {
        answer(r->client, 200, "application/json",
               str_fmt(arena,
                       "{\"initialize\":%u,\"register\":%u,\"token\":%u,\"refresh\":%u,"
                       "\"delete\":%u,\"call\":%u,\"unauthorized\":%u,\"resource\":\"%s\"}",
                       g.initializes, g.registrations, g.token_requests, g.refreshes, g.deletes,
                       g.calls, g.unauthorized, g.last_resource));
    } else {
        answer(r->client, 404, "text/plain", S("not here"));
    }
}

int main(int argc, char **argv) {
    g.registration = true;
    for (int i = 1; i < argc; i++) {
        g.auth |= !strcmp(argv[i], "--auth");
        g.sse |= !strcmp(argv[i], "--sse");
        g.scope_up |= !strcmp(argv[i], "--scope-up");
        g.expire |= !strcmp(argv[i], "--expire");
        if (!strcmp(argv[i], "--no-registration")) g.registration = false;
    }
    g.server = http_serve_start(0, NULL, NULL);
    if (!g.server) return 1;
    g.port = http_serve_port(g.server);
    printf("PORT %u\n", g.port);
    fflush(stdout);
    Arena *arena = arena_new(0);
    for (;;) {
        struct pollfd in = {.fd = 0, .events = POLLIN};
        if (poll(&in, 1, 0) > 0) {
            char byte;
            if (read(0, &byte, 1) <= 0) break; // the test is gone
        }
        arena_clear(arena);
        HttpServeRequest *requests;
        u32 n = http_serve_poll(g.server, arena, &requests);
        for (u32 i = 0; i < n; i++) serve(&requests[i], arena);
        if (!n) os_sleep_ms(2);
    }
    http_serve_stop(g.server);
    arena_free(arena);
    return 0;
}
