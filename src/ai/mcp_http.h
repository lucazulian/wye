// ai/mcp_http: the Streamable HTTP transport of the Model Context Protocol, for servers that
// are an address rather than a program. Headless.
//
// Every message Wye sends is a POST of its own. The answer to a request is a JSON object or a
// stream of server-sent events, which may carry the server's own requests and notifications
// before the answer; a notification or a response is answered 202. The session the server
// gives in MCP-Session-Id goes with every later request, and so does the protocol version
// once it is agreed. A GET opens a stream for what the server says unprompted, when it offers
// one (405 when it does not); it is opened again, with Last-Event-ID, when it ends.
//
// A request that fails at the HTTP level comes back as a JSON-RPC error with its id, so that
// whoever waits for it is answered. A 401 or a 403 is also told apart (mcp_http_problem), with
// the WWW-Authenticate header, for net/oauth.h; a 404 while a session is open means the server
// ended it.
#ifndef WYE_AI_MCP_HTTP_H
#define WYE_AI_MCP_HTTP_H

#include "net/http.h"

#include "base/arena.h"
#include "base/json.h"

#define MCP_HTTP_BODY_MAX MB(16)

typedef enum McpHttpProblem {
    MCP_HTTP_OK,
    MCP_HTTP_UNAUTHORIZED, // 401: a token is needed, or the one sent is no longer good
    MCP_HTTP_FORBIDDEN,    // 403: the token lacks a scope
    MCP_HTTP_SESSION_GONE, // 404 for a request that carried the session
} McpHttpProblem;

typedef struct McpHttp McpHttp;

// `url` is the endpoint; `headers` are added to every request as given (copied).
McpHttp *mcp_http_new(Str url, const HttpHeader *headers, u32 header_count,
                      void (*wake)(void *user), void *user);
// The access token sent as "Authorization: Bearer"; NULL or "" for none.
void mcp_http_set_token(McpHttp *h, const char *token);
// The agreed version, sent as MCP-Protocol-Version from now on.
void mcp_http_set_version(McpHttp *h, Str version);
// Forgets the session (to start a new one) and gives up every request under way, which are
// answered with an error.
void mcp_http_reset(McpHttp *h);
// Posts one JSON-RPC message.
void mcp_http_send(McpHttp *h, Str message);
// Opens the stream of what the server says unprompted (after initialization).
void mcp_http_listen(McpHttp *h);
// Main thread: the next message that arrived, parsed in arena: 1 one, 0 none.
int mcp_http_next(McpHttp *h, Arena *arena, const JsonValue **message);
// The last problem seen, and the WWW-Authenticate header that came with it; taken once.
McpHttpProblem mcp_http_problem(McpHttp *h, char *challenge, usize cap);
const char *mcp_http_session(const McpHttp *h); // "" for none
// Ends the session (DELETE, briefly waited for) and frees everything.
void mcp_http_free(McpHttp *h);

// The bytes of a response as they arrive, apart (the fuzzer): an SSE stream or a JSON body,
// by its type. Each message found is passed to fn.
typedef struct McpHttpReader {
    SseParser sse;
    ByteBuf json;
    bool stream, failed;
    char last_id[128]; // of the last event with an id
    u32 retry_ms;      // asked by the server for the next connection; 0: not said
} McpHttpReader;
void mcp_http_reader_init(McpHttpReader *r, Str content_type);
void mcp_http_reader_feed(McpHttpReader *r, Str bytes, void (*fn)(void *user, Str message),
                          void *user);
void mcp_http_reader_end(McpHttpReader *r, void (*fn)(void *user, Str message), void *user);
void mcp_http_reader_free(McpHttpReader *r);

#endif
