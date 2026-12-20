#include "ai/mcp_http.h"

#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INBOX_MAX 4096                // messages not yet read: past it the server is ignored
#define LISTEN_RETRY_NS 2000000000ull // the unprompted stream, opened again after it ends
#define LISTEN_FAILURES_MAX 5         // in a row, before it is given up on
#define DELETE_WAIT_NS 200000000ull   // how long ending the session is waited for

// --- reading answers ----------------------------------------------------------------------------

void mcp_http_reader_init(McpHttpReader *r, Str type) {
    *r = (McpHttpReader){0};
    sse_init(&r->sse, MCP_HTTP_BODY_MAX);
    usize semi = str_find_char(type, ';');
    Str base = str_trim(semi == STR_NPOS ? type : str_sub(type, 0, semi));
    r->stream = str_eq(base, S("text/event-stream"));
}

typedef struct Relay {
    McpHttpReader *r;
    void (*fn)(void *user, Str message);
    void *user;
} Relay;

// One message, or each of a batch (an array of them).
static void hand_on(Str text, void (*fn)(void *user, Str message), void *user) {
    text = str_trim(text);
    if (!text.len) return;
    if (text.ptr[0] != '[') {
        fn(user, text);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, text, NULL);
    for (u32 i = 0; v && v->type == JSON_ARRAY && i < v->item_count; i++) {
        ByteBuf one = {0};
        JsonWriter w = json_writer(&one);
        json_write_value(&w, v->items[i]);
        fn(user, (Str){(const char *)one.items, one.len});
        array_free(&one);
    }
    scratch_end(scratch);
}

static void on_event(void *user, Str event, Str data) {
    Relay *relay = user;
    // Only "message" events (or unnamed ones) carry JSON-RPC; an empty one primes reconnection.
    if (event.len && !str_eq(event, S("message"))) return;
    hand_on(data, relay->fn, relay->user);
}

void mcp_http_reader_feed(McpHttpReader *r, Str bytes, void (*fn)(void *user, Str message),
                          void *user) {
    if (r->failed) return;
    if (!r->stream) {
        if (r->json.len + bytes.len > MCP_HTTP_BODY_MAX) {
            r->failed = true;
            return;
        }
        array_append(&r->json, (const u8 *)bytes.ptr, bytes.len);
        return;
    }
    Relay relay = {r, fn, user};
    if (!sse_feed(&r->sse, bytes, on_event, &relay)) r->failed = true;
    snprintf(r->last_id, sizeof r->last_id, "%s", r->sse.last_id);
    r->retry_ms = r->sse.retry_ms;
}

void mcp_http_reader_end(McpHttpReader *r, void (*fn)(void *user, Str message), void *user) {
    if (r->failed || r->stream) return;
    hand_on((Str){(const char *)r->json.items, r->json.len}, fn, user);
}

void mcp_http_reader_free(McpHttpReader *r) {
    sse_free(&r->sse);
    array_free(&r->json);
}

// --- the transport ------------------------------------------------------------------------------

typedef struct Post {
    HttpCall *http;
    McpHttpReader reader;
    bool reading;  // the head arrived and the reader knows the type
    char *id;      // of the request it carries, as JSON; NULL for a notification or a response
    bool listen;   // the unprompted stream (a GET)
    bool answered; // its answer came
} Post;

struct McpHttp {
    char *url;
    HttpHeader *headers;
    u32 header_count;
    char *token;
    char version[32];
    char session[256];
    void (*wake)(void *user);
    void *user;
    Array(Post) posts;
    Array(char *) inbox;
    McpHttpProblem problem;
    char challenge[2048];
    // The unprompted stream.
    bool listening, listen_refused;
    u32 listen_failures;
    u64 listen_at_ns; // when to open it again; 0: now, when wanted
    char last_event[128];
    u32 retry_ms;
};

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

McpHttp *mcp_http_new(Str url, const HttpHeader *headers, u32 header_count,
                      void (*wake)(void *user), void *user) {
    McpHttp *h = calloc(1, sizeof *h);
    ASSERT(h);
    h->url = dup_str(url);
    h->wake = wake;
    h->user = user;
    h->headers = header_count ? calloc(header_count, sizeof *h->headers) : NULL;
    for (u32 i = 0; i < header_count; i++) {
        h->headers[i].name = (Str){dup_str(headers[i].name), headers[i].name.len};
        h->headers[i].value = (Str){dup_str(headers[i].value), headers[i].value.len};
    }
    h->header_count = header_count;
    return h;
}

void mcp_http_set_token(McpHttp *h, const char *token) {
    if (h->token) memset(h->token, 0, strlen(h->token));
    free(h->token);
    h->token = token && *token ? dup_str(str_from_cstr(token)) : NULL;
}

void mcp_http_set_version(McpHttp *h, Str version) {
    // Only what can go in a header.
    for (usize i = 0; i < version.len; i++)
        if ((u8)version.ptr[i] <= ' ' || (u8)version.ptr[i] >= 0x7f) return;
    snprintf(h->version, sizeof h->version, "%.*s", (int)MIN(version.len, sizeof h->version - 1),
             version.ptr);
}

const char *mcp_http_session(const McpHttp *h) {
    return h->session;
}

static void push_inbox(McpHttp *h, Str message) {
    if (h->inbox.len >= INBOX_MAX) return;
    array_push(&h->inbox, dup_str(message));
}

typedef struct PostOf {
    McpHttp *h;
    Post *p;
} PostOf;

// A message of an answer; the answer to the request it carries is noted.
static void on_message(void *user, Str message) {
    PostOf *of = user;
    push_inbox(of->h, message);
    if (!of->p->id || of->p->answered) return;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, message, NULL);
    const JsonValue *id = json_get(v, "id");
    if (id && !json_get(v, "method")) {
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_write_value(&w, id);
        of->p->answered = out.len == strlen(of->p->id) && !memcmp(out.items, of->p->id, out.len);
        array_free(&out);
    }
    scratch_end(scratch);
}

// An error answer to a request that will get no other.
static void fail_request(McpHttp *h, const char *id, const char *why) {
    if (!id) return;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_raw(&w, str_from_cstr(id));
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, -32000);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(why));
    json_end_object(&w);
    json_end_object(&w);
    push_inbox(h, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

static void post_free(Post *p) {
    http_free(p->http);
    mcp_http_reader_free(&p->reader);
    free(p->id);
}

static void start(McpHttp *h, const char *method, Str body, char *id, bool listen) {
    ArenaMark scratch = scratch_begin(NULL);
    HttpHeader *headers = arena_alloc_n(scratch.arena, HttpHeader, h->header_count + 8);
    u32 n = 0;
    for (u32 i = 0; i < h->header_count; i++) headers[n++] = h->headers[i];
    headers[n++] = (HttpHeader){S("Accept"), listen ? S("text/event-stream")
                                                    : S("application/json, text/event-stream")};
    if (body.len) headers[n++] = (HttpHeader){S("Content-Type"), S("application/json")};
    if (h->session[0]) headers[n++] = (HttpHeader){S("Mcp-Session-Id"), str_from_cstr(h->session)};
    if (h->version[0])
        headers[n++] = (HttpHeader){S("MCP-Protocol-Version"), str_from_cstr(h->version)};
    if (h->token)
        headers[n++] =
            (HttpHeader){S("Authorization"), str_fmt(scratch.arena, "Bearer %s", h->token)};
    if (listen && h->last_event[0])
        headers[n++] = (HttpHeader){S("Last-Event-ID"), str_from_cstr(h->last_event)};
    HttpRequest req = {.method = method,
                       .url = str_from_cstr(h->url),
                       .headers = headers,
                       .header_count = n,
                       .body = body,
                       .body_limit = listen ? 0 : MCP_HTTP_BODY_MAX,
                       // A stream that says nothing for this long is opened again.
                       .idle_timeout_ms = listen ? 600000 : 300000};
    Post p = {.http = http_start(&req, h->wake, h->user), .id = id, .listen = listen};
    array_push(&h->posts, p);
    scratch_end(scratch);
}

void mcp_http_send(McpHttp *h, Str message) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, message, NULL);
    const JsonValue *id = json_get(v, "id");
    char *id_text = NULL;
    if (id && json_get(v, "method")) { // a request: it waits for an answer
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_write_value(&w, id);
        id_text = dup_str((Str){(const char *)out.items, out.len});
        array_free(&out);
    }
    scratch_end(scratch);
    start(h, "POST", message, id_text, false);
}

void mcp_http_listen(McpHttp *h) {
    h->listening = true;
}

void mcp_http_reset(McpHttp *h) {
    for (usize i = 0; i < h->posts.len; i++) {
        fail_request(h, h->posts.items[i].id, "the session was started again");
        post_free(&h->posts.items[i]);
    }
    array_clear(&h->posts);
    h->session[0] = h->version[0] = h->last_event[0] = 0;
    h->listening = h->listen_refused = false;
    h->listen_failures = 0;
}

// The head of an answer has arrived: what it says about the session, and its type.
static void head_arrived(McpHttp *h, Post *p) {
    Str value;
    if (http_header(p->http, "mcp-session-id", &value) && value.len &&
        value.len < sizeof h->session) {
        bool visible = true;
        for (usize i = 0; i < value.len && visible; i++)
            visible = value.ptr[i] >= 0x21 && value.ptr[i] <= 0x7e;
        if (visible) snprintf(h->session, sizeof h->session, "%.*s", STR_ARG(value));
    }
    Str type = S("");
    http_header(p->http, "content-type", &type);
    mcp_http_reader_init(&p->reader, type);
    p->reading = true;
}

static void on_body(void *user, Str bytes) {
    PostOf *of = user;
    if (http_status(of->p->http) / 100 != 2) return; // an error's body says nothing we use
    if (!of->p->reading) head_arrived(of->h, of->p);
    mcp_http_reader_feed(&of->p->reader, bytes, on_message, of);
}

static void set_problem(McpHttp *h, McpHttpProblem problem, Post *p) {
    h->problem = problem;
    Str value = S("");
    http_header(p->http, "www-authenticate", &value);
    snprintf(h->challenge, sizeof h->challenge, "%.*s",
             (int)MIN(value.len, sizeof h->challenge - 1), value.ptr);
}

// A request is over: what its status means.
static void finished(McpHttp *h, Post *p) {
    int status = http_status(p->http);
    const char *error = http_error(p->http);
    if (p->listen) {
        h->listening = !(status == 405 || status == 404 || status == 401 || status == 403);
        h->listen_refused = !h->listening;
        if (status / 100 == 2 && !error) {
            h->listen_failures = 0;
        } else {
            h->listen_failures++;
        }
        if (h->listen_failures >= LISTEN_FAILURES_MAX) h->listening = false;
        if (p->reading) snprintf(h->last_event, sizeof h->last_event, "%s", p->reader.last_id);
        u32 retry = p->reading ? p->reader.retry_ms : 0;
        h->listen_at_ns =
            os_now_ns() + (retry ? (u64)MIN(retry, 60000u) * 1000000ull : LISTEN_RETRY_NS);
        if (status == 401) set_problem(h, MCP_HTTP_UNAUTHORIZED, p);
        return;
    }
    if (!error && status / 100 == 2) {
        if (!p->reading) head_arrived(h, p);
        PostOf of = {h, p};
        mcp_http_reader_end(&p->reader, on_message, &of);
        if (p->reader.failed) {
            fail_request(h, p->id, "the server's answer was too large or malformed");
        } else if (p->id && !p->answered) {
            // A 202, or a stream that ended without the answer: the request will get none.
            fail_request(h, p->id,
                         status == 202 ? "the server accepted the request without an answer"
                                       : "the server's stream ended without the answer");
        }
        return;
    }
    char why[200];
    if (error) {
        snprintf(why, sizeof why, "%s", error);
    } else if (status == 401) {
        set_problem(h, MCP_HTTP_UNAUTHORIZED, p);
        snprintf(why, sizeof why, "the server asks to sign in");
    } else if (status == 403) {
        set_problem(h, MCP_HTTP_FORBIDDEN, p);
        snprintf(why, sizeof why, "the server refused: 403");
    } else if (status == 404 && h->session[0]) {
        h->problem = MCP_HTTP_SESSION_GONE;
        snprintf(why, sizeof why, "the server ended the session");
    } else {
        snprintf(why, sizeof why, "the server answered %d", status);
    }
    fail_request(h, p->id, why);
}

int mcp_http_next(McpHttp *h, Arena *arena, const JsonValue **message) {
    for (usize i = 0; i < h->posts.len;) {
        Post *p = &h->posts.items[i];
        PostOf of = {h, p};
        if (http_poll(p->http, on_body, &of)) {
            i++;
            continue;
        }
        finished(h, p);
        post_free(p);
        array_remove(&h->posts, i);
    }
    bool open = false;
    for (usize i = 0; i < h->posts.len; i++) open |= h->posts.items[i].listen;
    if (h->listening && !open && os_now_ns() >= h->listen_at_ns) start(h, "GET", S(""), NULL, true);
    while (h->inbox.len) {
        char *text = h->inbox.items[0];
        array_remove(&h->inbox, 0);
        const JsonValue *v = json_parse(arena, str_from_cstr(text), NULL);
        free(text);
        if (v && v->type == JSON_OBJECT) {
            *message = v;
            return 1;
        }
    }
    return 0;
}

McpHttpProblem mcp_http_problem(McpHttp *h, char *challenge, usize cap) {
    McpHttpProblem p = h->problem;
    if (cap) snprintf(challenge, cap, "%s", h->challenge);
    h->problem = MCP_HTTP_OK;
    h->challenge[0] = 0;
    return p;
}

void mcp_http_free(McpHttp *h) {
    if (!h) return;
    for (usize i = 0; i < h->posts.len; i++) post_free(&h->posts.items[i]);
    array_clear(&h->posts);
    if (h->session[0]) {
        // The server may let the session go now rather than when it times out.
        start(h, "DELETE", S(""), NULL, false);
        u64 until = os_now_ns() + DELETE_WAIT_NS;
        Post *p = &h->posts.items[0];
        while (os_now_ns() < until && http_poll(p->http, NULL, NULL)) os_sleep_ms(5);
        post_free(p);
    }
    array_free(&h->posts);
    for (usize i = 0; i < h->inbox.len; i++) free(h->inbox.items[i]);
    array_free(&h->inbox);
    for (u32 i = 0; i < h->header_count; i++) {
        free((char *)h->headers[i].name.ptr);
        memset((char *)h->headers[i].value.ptr, 0, h->headers[i].value.len);
        free((char *)h->headers[i].value.ptr);
    }
    free(h->headers);
    mcp_http_set_token(h, NULL);
    free(h->url);
    free(h);
}
