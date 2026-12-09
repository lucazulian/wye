// ai/mcp: JSON-RPC over the stdin and stdout of a child process, one message
// per line, and on top of it a client of the Model Context Protocol: the
// tools of a server, and calls to them. Headless.
//
// A server is a program the person named in their own settings. What it
// sends is not trusted: every size is bounded, every field checked.
#ifndef WYE_AI_MCP_H
#define WYE_AI_MCP_H

#include "net/spawn.h"
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"

#define RPC_LINE_MAX MB(16) // one message
#define MCP_MAX_TOOLS 256
#define MCP_MAX_RESULT KB(256)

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

// --- the Model Context Protocol ---------------------------------------------------------

typedef enum McpState { MCP_STARTING, MCP_READY, MCP_FAILED } McpState;

typedef struct McpTool {
    char *name, *description;
    char *schema; // a JSON object
} McpTool;

typedef struct McpServer McpServer;

// Never NULL: a server that cannot be started is one that has failed.
McpServer *mcp_start(const char *name, char *const argv[], char *const env[], const char *cwd,
                     const char *log, void (*wake)(void *user), void *user);
// Main thread: reads what arrived.
void mcp_poll(McpServer *s);
McpState mcp_state(const McpServer *s);
const char *mcp_name(const McpServer *s);
const char *mcp_error(const McpServer *s); // why it failed
u32 mcp_tool_count(const McpServer *s);
const McpTool *mcp_tool(const McpServer *s, u32 index);
// Calls a tool; arguments is a JSON object. Returns a number for mcp_result.
u64 mcp_call(McpServer *s, Str tool, Str arguments);
// True once the call is over, one way or another; the text is in arena.
bool mcp_result(McpServer *s, u64 call, Arena *arena, Str *text, bool *is_error);
void mcp_stop(McpServer *s);

// The reading of answers, apart (also for the fuzzer).
u32 mcp_parse_tools(const JsonValue *result, McpTool *out, u32 max);
void mcp_tool_free(McpTool *t);
Str mcp_parse_result(const JsonValue *result, Arena *arena, bool *is_error);

#endif
