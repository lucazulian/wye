// net/control: the control socket of a running Wye, through which scripts and agents drive it
// (the `wye ctl` command is its client). Headless.
//
// One Unix-domain socket per project window, readable and writable by its user alone, at
// control_socket_path. The protocol is JSON-RPC 2.0, one message per line: a request
// {"jsonrpc":"2.0","id":ID,"method":"...","params":{...}} gets one response with the same id,
// now or later (a wait is answered when what it waits for has happened). Notifications (no id)
// are not used. What a client sends is hostile input: a line that is too long or is not a
// request gets an error and nothing else happens.
#ifndef WYE_NET_CONTROL_H
#define WYE_NET_CONTROL_H

#include "base/arena.h"
#include "base/json.h"
#include "base/str.h"

#define CONTROL_LINE_MAX MB(4) // bytes of one request or response
#define CONTROL_CLIENTS_MAX 16

// JSON-RPC's error codes, and Wye's own.
enum {
    CONTROL_PARSE_ERROR = -32700,
    CONTROL_INVALID_REQUEST = -32600,
    CONTROL_NO_METHOD = -32601,
    CONTROL_INVALID_PARAMS = -32602,
    CONTROL_FAILED = -32000, // the request was understood and could not be done
};

typedef struct ControlRequest {
    u32 client; // who to answer; stays valid while that client is connected
    Str id;     // the request's id, as JSON, to send back
    Str method;
    const JsonValue *params; // an object; an empty one when it gave none
} ControlRequest;

// One line of a client: false with a JSON-RPC error code and message when it is not a request.
// *out's id is filled whenever the line had one, so that the error can be answered.
bool control_parse(Arena *arena, Str line, ControlRequest *out, int *code, Str *error);

// Where the control socket of the project in `root` is: <runtime>/wye-<uid>/<hash>.sock, where
// <runtime> is $XDG_RUNTIME_DIR, else $TMPDIR, else /tmp. The folder is made, private, when
// `make` is true. Empty when the folder is there and is not this user's own private folder
// (a link, another user's, open to others): no socket is made or looked for in it.
Str control_socket_path(Arena *arena, Str root, bool make);

typedef struct ControlServer ControlServer;

// Listens at path. `wake` (may be NULL) is called from another thread when something arrived.
ControlServer *control_listen(const char *path, void (*wake)(void *user), void *user, Str *error,
                              Arena *arena);
// Stops listening, closes every client and removes the socket.
void control_close(ControlServer *s);
// Accepts clients, reads what they sent and writes what is waiting for them. Returns the
// requests that arrived, in arena; malformed lines are answered here.
u32 control_poll(ControlServer *s, Arena *arena, ControlRequest **out);
// The answer to a request: its result (JSON), or an error.
void control_reply(ControlServer *s, u32 client, Str id, Str result);
void control_fail(ControlServer *s, u32 client, Str id, int code, Str message);
// Whether the client is still there, for answers given later.
bool control_client_alive(const ControlServer *s, u32 client);

// The client side: one request, its result (JSON) or the error's message. Blocks up to
// timeout_ms (0: for ever). code is 0 on success, a JSON-RPC code for an error Wye sent, or -1
// when Wye could not be reached or did not answer.
bool control_call(const char *path, Str method, Str params, u32 timeout_ms, Arena *arena,
                  Str *result, Str *error, int *code);

#endif
