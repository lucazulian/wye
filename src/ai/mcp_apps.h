// ai/mcp_apps: the host of MCP Apps, the interactive views a server's tool can come with (the
// MCP extension "io.modelcontextprotocol/ui"). Headless.
//
// Wye draws no web pages, so a view opens in the person's browser. A small server on
// 127.0.0.1 (net/http_serve.h) serves, for each app, a host page at
// http://127.0.0.1:PORT/app/TOKEN that holds the view in a sandboxed iframe from another
// origin, http://localhost:PORT/view/TOKEN, served with the Content-Security-Policy the view's
// resource asks for (and nothing wider). The host page relays the view's JSON-RPC messages
// (postMessage) to Wye with POST /rpc/TOKEN, and takes Wye's messages for the view by asking
// GET /events/TOKEN, which waits until there are some.
//
// What the view may do:
//   ui/initialize            answered with the host's context (theme, display mode)
//   tools/call               a tool of the same server whose visibility has "app"; under the
//                            person's permission for it (an "ask" waits for their yes)
//   resources/read, tools/list   passed to the server
//   ui/message               becomes the person's next message in the thread that ran the tool
//   ui/update-model-context  goes with the thread's next message
//   ui/open-link             opens an http(s) address in the browser, through the app
// Once the view says it is initialized it is sent the tool's input, then its result (or that
// it was cancelled). A page, a token: what has no token of an open app is not served.
#ifndef WYE_AI_MCP_APPS_H
#define WYE_AI_MCP_APPS_H

#include "ai/mcp.h"

#define MCP_APPS_PROTOCOL "2026-01-26" // the version of MCP Apps this host speaks
#define MCP_APPS_MAX 64                // apps open at once; the oldest goes first

typedef struct McpAppHost McpAppHost;

// `wake` is called from another thread when a page sent something.
McpAppHost *mcp_apps_new(void (*wake)(void *user), void *user);
void mcp_apps_free(McpAppHost *h);
// "dark" or "light", told to the views.
void mcp_apps_set_theme(McpAppHost *h, const char *theme);

// An app for a call of `tool` (which has a ui_resource) by `owner` (an AiAgent). Returns its
// number, and its page in *url (in arena); 0 when the server on 127.0.0.1 cannot listen.
u32 mcp_apps_open(McpAppHost *h, const void *owner, McpServer *server, const McpTool *tool,
                  Str arguments, Arena *arena, Str *url);
// The call ended: its result as the server sent it (a CallToolResult), or `error` (then the
// view is told the call was cancelled, with that reason).
void mcp_apps_result(McpAppHost *h, u32 app, Str raw, Str error);
// Serves the pages and moves the views' requests on. Main thread.
void mcp_apps_poll(McpAppHost *h);
u32 mcp_apps_count(const McpAppHost *h);
// The address of an open app's page, or "".
Str mcp_apps_url(const McpAppHost *h, u32 app, Arena *arena);

// What a view asks of the thread that owns it: a message to send (true, in arena), and what to
// tell the model with the next message ("" for nothing; taken once).
bool mcp_apps_take_message(McpAppHost *h, const void *owner, Arena *arena, Str *text);
Str mcp_apps_take_context(McpAppHost *h, const void *owner, Arena *arena);

// What needs the person: a tool call a view asks for under "ask"...
typedef struct McpAppAsk {
    u64 id;
    char server[64];
    char tool[129];
    char arguments[1024]; // cut when long
} McpAppAsk;
bool mcp_apps_next_ask(McpAppHost *h, McpAppAsk *out);
void mcp_apps_answer(McpAppHost *h, u64 ask, bool allow);
// ...an address a view asks to open (http or https only), and a page just opened.
bool mcp_apps_next_link(McpAppHost *h, char *url, usize cap);
bool mcp_apps_next_opened(McpAppHost *h, char *url, usize cap);

// The apps of an owner that goes, or of a server that stops, are closed.
void mcp_apps_forget_owner(McpAppHost *h, const void *owner);
void mcp_apps_forget_server(McpAppHost *h, const McpServer *server);

// The Content-Security-Policy of a view, from its resource's _meta.ui (JSON): the domains it
// declares, each checked, and nothing it does not (in arena).
Str mcp_apps_csp(Arena *arena, Str meta);

#endif
