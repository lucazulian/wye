// net/http_serve: a small HTTP/1.1 server on the loopback interface, for pages that the
// person's browser opens and that talk back to Wye: the end of an OAuth sign-in (net/oauth.h)
// and the pages of MCP Apps (ai/mcp_apps.h). Headless.
//
// One request per connection (every answer closes it). A watcher thread waits for
// connections and bytes and wakes the main thread, which accepts, reads, parses and answers in
// http_serve_poll. A request may be answered later: the connection waits, which is how a page
// asks "anything new?" and is told when there is.
//
// What a browser sends is hostile input: the head and the body are bounded, and anything
// that is not a request of the expected shape is answered with 400 and closed.
#ifndef WYE_NET_HTTP_SERVE_H
#define WYE_NET_HTTP_SERVE_H

#include "net/http.h"

#include "base/arena.h"

#define HTTP_SERVE_HEAD_MAX KB(16)
#define HTTP_SERVE_BODY_MAX MB(4)
#define HTTP_SERVE_CLIENTS_MAX 32

typedef struct HttpServeRequest {
    u32 client; // who to answer; valid while that connection is open
    Str method; // "GET", "POST"...
    Str target; // the path and the query, as sent ("/callback?code=...")
    Str path;   // the part of target before "?"
    Str query;  // the part after it, without the "?"; empty for none
    Str head;   // the request line and the headers, for http_serve_header
    Str body;   // as long as Content-Length said; empty without one
} HttpServeRequest;

// One request at the start of `bytes`: 1 complete (`*used` bytes of it), 0 more is needed,
// -1 not a request this server takes (a malformed line, a chunked body, too large).
// The request's fields point into `bytes`.
int http_serve_parse(Str bytes, HttpServeRequest *out, usize *used);
// A header of a request, by name without regard to case.
bool http_serve_header(const HttpServeRequest *r, const char *name, Str *value);
// The value of `name` in a query string or a form body (a=1&b=2), decoded (%XX and +), in
// arena. False when it is not there or is not well formed.
bool http_form_value(Str form, const char *name, Arena *arena, Str *out);
// `s` encoded for a query string or a form body: everything but unreserved characters as %XX.
Str http_form_encode(Arena *arena, Str s);

typedef struct HttpServer HttpServer;

// Listens on 127.0.0.1 at `port` (0: any free one). NULL when it cannot (the port is taken).
// `wake` (may be NULL) is called from another thread when something arrived.
HttpServer *http_serve_start(u16 port, void (*wake)(void *user), void *user);
u16 http_serve_port(const HttpServer *s);
// Closes every connection and stops listening.
void http_serve_stop(HttpServer *s);
// Accepts, reads and writes. Returns the requests that are complete, in arena; malformed ones
// are answered here. Each request is returned once.
u32 http_serve_poll(HttpServer *s, Arena *arena, HttpServeRequest **out);
// The answer to a request, then the connection closes. `type` is the Content-Type; `headers`
// are added as given. A client that is gone is no error.
void http_serve_respond(HttpServer *s, u32 client, int status, const char *type,
                        const HttpHeader *headers, u32 header_count, Str body);
bool http_serve_alive(const HttpServer *s, u32 client);

#endif
