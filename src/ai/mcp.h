// ai/mcp: a client of the Model Context Protocol: the tools of a server, and calls to them.
// Headless.
//
// A server is either a program, talked to as JSON-RPC over its stdin and stdout, one message
// per line, or an address, talked to over Streamable HTTP (ai/mcp_http.h). An address may ask
// for a sign-in with OAuth (net/oauth.h): the server then waits in MCP_SIGN_IN until the person
// signs in (mcp_sign_in), and the sign-in is kept, in a file of theirs alone, for the next time.
//
// Each tool carries the person's permission for it (ask, allow, deny), what it says of itself
// (read only, the view of an MCP App) and who may call it (the model, the app's view).
//
// A server is one the person named in their own settings. What it sends is not trusted: every
// size is bounded, every field checked.
#ifndef WYE_AI_MCP_H
#define WYE_AI_MCP_H

#include "net/http.h"
#include "net/spawn.h"
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"

#define RPC_LINE_MAX MB(16) // one message
#define MCP_MAX_TOOLS 256
#define MCP_MAX_RESULT KB(256)
#define MCP_VERSION "2025-11-25"
// The extension of MCP Apps, and the type of the pages it serves.
#define MCP_APPS_EXTENSION "io.modelcontextprotocol/ui"
#define MCP_APPS_MIME "text/html;profile=mcp-app"

// --- messages, one per line ---------------------------------------------------------

// The next line of in from *pos, which moves past it. 1 a line, 0 none yet,
// -1 a line longer than max.
int jsonl_next(const ByteBuf *in, usize *pos, usize max, Str *line);

typedef struct RpcPeer {
    AiProcess *process;
    ByteBuf in;
    usize pos;
    i64 next_id;
    u32 noise; // lines that were not messages
    bool closed;
} RpcPeer;

// False (see errno) when the program cannot be started.
bool rpc_peer_start(RpcPeer *p, char *const argv[], char *const env[], const char *cwd,
                    const char *log, void (*wake)(void *user), void *user);
// The next message, parsed in arena: 1 one, 0 none yet, -1 the other side is
// gone or sends what cannot be messages.
int rpc_peer_next(RpcPeer *p, Arena *arena, const JsonValue **message);
// params, result: JSON text; empty for none.
i64 rpc_peer_request(RpcPeer *p, const char *method, Str params);
void rpc_peer_notify(RpcPeer *p, const char *method, Str params);
void rpc_peer_respond(RpcPeer *p, const JsonValue *id, Str result);
void rpc_peer_fail(RpcPeer *p, const JsonValue *id, int code, const char *message);
void rpc_peer_stop(RpcPeer *p);

// The JSON-RPC messages themselves, appended to out.
void rpc_write_request(ByteBuf *out, i64 id, const char *method, Str params);
void rpc_write_notify(ByteBuf *out, const char *method, Str params);
void rpc_write_respond(ByteBuf *out, const JsonValue *id, Str result);
void rpc_write_fail(ByteBuf *out, const JsonValue *id, int code, const char *message);

// --- the Model Context Protocol ---------------------------------------------------------

typedef enum McpState {
    MCP_STARTING,
    MCP_READY,
    MCP_FAILED,
    MCP_SIGN_IN,    // the server asks for a sign-in: mcp_sign_in starts it
    MCP_SIGNING_IN, // under way: the browser, then the token
} McpState;

typedef enum McpPermission { MCP_ASK, MCP_ALLOW, MCP_DENY } McpPermission;
// "ask", "allow", "deny"; *ok false (and MCP_ASK) for anything else.
McpPermission mcp_permission_parse(Str s, bool *ok);
const char *mcp_permission_name(McpPermission p);

enum {
    MCP_VISIBLE_MODEL = 1, // offered to the model
    MCP_VISIBLE_APP = 2,   // callable from an MCP App's view
};

typedef struct McpTool {
    char *name, *description;
    char *schema;             // a JSON object
    char *ui_resource;        // "ui://..." of the view of an MCP App, or NULL
    u8 visibility;            // MCP_VISIBLE_*
    bool read_only;           // its annotations say it changes nothing
    McpPermission permission; // the person's, from the server's settings
} McpTool;

// A rule of the settings: this tool, this permission.
typedef struct McpToolRule {
    const char *tool;
    McpPermission permission;
} McpToolRule;

typedef struct McpConfig {
    const char *name;
    // A program...
    char *const *argv;
    char *const *env;
    const char *cwd;
    const char *log;
    // ...or an address, with headers for every request.
    const char *url;
    const HttpHeader *headers;
    u32 header_count;
    // Signing in to an address: where sign-ins are kept (NULL: nowhere, every run signs in
    // again), and a client the person registered themselves (empty: Wye registers one).
    const char *auth_dir;
    const char *client_id, *client_secret, *scope;
    u16 callback_port;
    // The permission of a tool that no rule names, and the rules.
    McpPermission permission;
    const McpToolRule *rules;
    u32 rule_count;
    bool apps; // MCP Apps are offered to the server
} McpConfig;

typedef struct McpServer McpServer;

// Never NULL: a server that cannot be started is one that has failed.
McpServer *mcp_open(const McpConfig *config, void (*wake)(void *user), void *user);
// A program, with every tool asked for and no apps.
McpServer *mcp_start(const char *name, char *const argv[], char *const env[], const char *cwd,
                     const char *log, void (*wake)(void *user), void *user);
// Main thread: reads what arrived.
void mcp_poll(McpServer *s);
McpState mcp_state(const McpServer *s);
const char *mcp_name(const McpServer *s);
const char *mcp_error(const McpServer *s); // why it failed, or why the sign-in did
bool mcp_is_remote(const McpServer *s);
// Bumped when the list of tools changes (the server said so and sent the new one).
u32 mcp_tools_revision(const McpServer *s);
u32 mcp_tool_count(const McpServer *s);
// NULL past the end.
const McpTool *mcp_tool(const McpServer *s, u32 index);
const McpTool *mcp_tool_named(const McpServer *s, Str name);
// The person's answer kept for the rest of the run: the tool's permission until the settings
// start the server again.
void mcp_set_permission(McpServer *s, Str tool, McpPermission permission);
// Calls a tool; arguments is a JSON object. Returns a number for mcp_result.
u64 mcp_call(McpServer *s, Str tool, Str arguments);
// True once the call is over, one way or another; the text is in arena.
bool mcp_result(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error);
// The same, with the result as the server sent it (a CallToolResult, JSON), or an empty
// string when the call failed before one came.
bool mcp_result_raw(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error, Str *raw);
// Any request (resources/read, tools/call for an app's view...); params is a JSON object.
u64 mcp_request(McpServer *s, const char *method, Str params);
// True once answered: the result as JSON, or an error's message in *error (then *result is
// empty).
bool mcp_response(McpServer *s, u64 request, Arena *arena, Str *result, Str *error);
// The HTML of an app's view (a "ui://" resource): requested once, then kept. True with the
// page, its own _meta.ui (JSON, "{}" when none) once read; false while it is read. *error is
// non-empty when it cannot be.
bool mcp_ui_resource(McpServer *s, Str uri, Arena *arena, Str *html, Str *meta, Str *error);

// Signing in: in MCP_SIGN_IN, starts the sign-in (the browser is to open mcp_sign_in_url).
void mcp_sign_in(McpServer *s);
// The address the person's browser is to open while signing in; "" when there is none. The
// same address each time until the sign-in ends.
const char *mcp_sign_in_url(const McpServer *s);
// Forgets the sign-in kept for this server, and starts again.
void mcp_sign_out(McpServer *s);
void mcp_stop(McpServer *s);

// The reading of answers, apart (also for the fuzzer).
u32 mcp_parse_tools(const JsonValue *result, McpTool *out, u32 max);
void mcp_tool_free(McpTool *t);
Str mcp_parse_result(const JsonValue *result, Arena *arena, bool *is_error);
// The page of a resources/read answer for `uri`: its text (or its blob decoded), and its _meta.ui
// as JSON. False when it holds no HTML page of MCP Apps' type.
bool mcp_parse_ui_resource(const JsonValue *result, Str uri, Arena *arena, Str *html, Str *meta);

#endif
