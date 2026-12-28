// net/http: an HTTP/1.1 client with streaming responses. Headless.
//
// Three layers, each usable alone:
//   HttpParser  a response as it arrives: status, headers, a body with a
//               Content-Length, in chunks, or until the connection closes
//   SseParser   Server-Sent Events out of such a body
//   HttpCall    one request on a thread of its own; the main thread polls it
//
// http:// goes over a plain socket. https:// goes through the system's curl,
// run as a child process that only does the TLS: the whole request is handed
// to it on pipes (nothing secret is on its command line) and what it prints,
// the raw response, goes through the same parser.
//
// Everything that comes from the other side is bounded and validated.
#ifndef WYE_HTTP_H
#define WYE_HTTP_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define HTTP_MAX_HEAD KB(64)      // status line and headers of one response
#define HTTP_MAX_CHUNK_LINE 256   // a chunk's size and its extensions
#define HTTP_MAX_TRAILERS KB(8)   // what may follow the last chunk
#define HTTP_DEFAULT_BODY MB(256) // a body, when the caller sets no limit
#define SSE_DEFAULT_EVENT MB(16)  // one event

typedef struct HttpUrl {
    bool https;
    char host[256];
    u16 port;
    char path[4096]; // with the query; at least "/"
} HttpUrl;

// "http://host[:port][/path]" or "https://...". No user names, no spaces.
bool http_parse_url(Str url, HttpUrl *out);

// --- the response -------------------------------------------------------------

typedef enum HttpState {
    HTTP_HEAD,
    HTTP_BODY_LENGTH,
    HTTP_BODY_CLOSE, // the body is whatever comes until the stream ends
    HTTP_CHUNK_SIZE,
    HTTP_CHUNK_DATA,
    HTTP_CHUNK_END,
    HTTP_TRAILERS,
    HTTP_DONE,
    HTTP_FAILED,
} HttpState;

typedef void (*HttpBodyFn)(void *user, Str bytes);

typedef struct HttpParser {
    HttpState state;
    int status;        // 0 until the head is complete
    const char *error; // what was wrong, once failed
    ByteBuf head;      // the status line and the headers, as received
    ByteBuf line;      // a chunk-size line or the trailers so far
    u64 remaining;     // of the body or of the chunk
    u64 body_bytes, body_limit;
    HttpBodyFn on_body;
    void *user;
} HttpParser;

// body_limit 0 means HTTP_DEFAULT_BODY. on_body may be NULL.
void http_parser_init(HttpParser *p, u64 body_limit, HttpBodyFn on_body, void *user);
void http_parser_free(HttpParser *p);
// More bytes of the response. False once it has failed.
bool http_parser_feed(HttpParser *p, Str bytes);
// The stream ended. False when the response was cut short.
bool http_parser_finish(HttpParser *p);
// A header of the response, by name without regard to case.
bool http_parser_header(const HttpParser *p, const char *name, Str *value);

// --- server-sent events ---------------------------------------------------------

typedef void (*SseFn)(void *user, Str event, Str data);

typedef struct SseParser {
    ByteBuf line, data;
    char event[64];
    char last_id[128]; // the last "id" field, which outlives its event (a reconnection sends it)
    u32 retry_ms;      // the last "retry" field: how long to wait before reconnecting; 0: unsaid
    usize limit;
    bool after_cr, has_data, failed;
} SseParser;

void sse_init(SseParser *s, usize limit); // 0: SSE_DEFAULT_EVENT
void sse_free(SseParser *s);
// Calls fn for every event completed by these bytes. False once an event was
// larger than the limit.
bool sse_feed(SseParser *s, Str bytes, SseFn fn, void *user);

// --- a request --------------------------------------------------------------------

typedef struct HttpHeader {
    Str name, value;
} HttpHeader;

typedef struct HttpRequest {
    const char *method; // "GET", "POST"
    Str url;
    const HttpHeader *headers;
    u32 header_count;
    Str body;
    u64 body_limit;      // of the response; 0: HTTP_DEFAULT_BODY
    u32 idle_timeout_ms; // nothing arrives for this long: give up. 0: five minutes
    bool via_curl;       // through curl even for http:// (the tests)
    // A Unix socket to connect to instead of the URL's host and port (http:// only); the
    // host still goes in the Host header. NULL or empty: none.
    const char *unix_socket;
    // Asked of every address the host's name resolves to, on the request's own thread, before
    // anything connects to it: `bytes` holds 4 bytes, or 16 when `v6`. An address it refuses is
    // not connected to, and a name with no other fails the request. With curl the name is
    // resolved here and curl is told the address, so the one checked is the one reached.
    // NULL: any address.
    bool (*address_ok)(const u8 *bytes, bool v6);
} HttpRequest;

typedef struct HttpCall HttpCall;

// Starts the request; everything in req is copied. `wake` is called from
// another thread whenever there is something to poll for. Never NULL: a
// request that cannot be made fails at the first poll.
HttpCall *http_start(const HttpRequest *req, void (*wake)(void *user), void *user);
// Main thread: runs what arrived through the parser; body bytes go to on_body.
// False once the call is over (see http_error).
bool http_poll(HttpCall *c, HttpBodyFn on_body, void *user);
int http_status(const HttpCall *c); // 0 while the head has not arrived
// NULL when the response arrived whole (whatever its status).
const char *http_error(const HttpCall *c);
bool http_header(const HttpCall *c, const char *name, Str *value);
// The status line and the headers as they arrived; empty until the head is complete.
Str http_head(const HttpCall *c);
// Stops the request and frees it. Safe at any time.
void http_free(HttpCall *c);

// The exact bytes sent for a request over a plain socket, and the configuration
// given to curl for the same. False when a header holds a line break.
bool http_build_request(const HttpRequest *req, const HttpUrl *url, ByteBuf *out);
bool http_build_curl_config(const HttpRequest *req, ByteBuf *out);

#endif
