// The Jupyter messaging protocol (version 5), the side of a client: the connection file that
// tells a kernel where to listen, messages built and signed with HMAC-SHA256, messages from
// the kernel checked and read, and what they mean for a notebook (JupyterEvent). The bytes
// travel as ZeroMQ messages (net/zmtp.h); JupyterClient is the four connections to a kernel.
//
// A kernel is another program, and its messages are untrusted: one that is not signed with
// the connection's key, or is not the JSON the protocol says, is dropped.
#ifndef WYE_JUPYTER_H
#define WYE_JUPYTER_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

typedef struct JupyterConnection {
    char ip[64];
    u16 shell_port, iopub_port, stdin_port, control_port, hb_port;
    char key[128]; // what messages are signed with; "" for none
} JupyterConnection;

// A connection on this machine with five ports that are free now and a new key. False when
// no port could be had.
bool jupyter_connection_new(JupyterConnection *out);
// The file a kernel is started with (`-f FILE`), as JSON.
Str jupyter_connection_write(Arena *arena, const JupyterConnection *c);
// Reads such a file. Only TCP and HMAC-SHA256 are taken.
bool jupyter_connection_parse(Arena *arena, Str text, JupyterConnection *out);

#define JUPYTER_ID_LEN 32

// The parts of a message to send: "<IDS|MSG>", the signature, the header, an empty parent,
// empty metadata and the content. `content` is a JSON object as text. `id` receives the
// message's id, which the replies name as their parent.
void jupyter_message(Arena *arena, Str key, Str session, const char *type, Str content,
                     char id[JUPYTER_ID_LEN + 1], Str parts[6]);

typedef struct JupyterMsg {
    Str type;      // header.msg_type
    Str id;        // header.msg_id
    Str parent_id; // parent_header.msg_id, or ""
    const JsonValue *content;
} JupyterMsg;

// Reads a message from the kernel: finds the delimiter, checks the signature against the
// key (when there is one) and parses the JSON. False for anything else.
bool jupyter_parse(Arena *arena, const Str *parts, u32 count, Str key, JupyterMsg *out);

typedef enum JupyterEventKind {
    JUPYTER_NONE,   // a message that means nothing here
    JUPYTER_STATUS, // the kernel is `state`: "busy", "idle", "starting"
    JUPYTER_STREAM, // text printed: `text`, on stderr when is_stderr
    JUPYTER_OUTPUT, // a value, a picture or an error: `output` is its nbformat object
    JUPYTER_CLEAR,  // the outputs so far are to go
    JUPYTER_INPUT,  // the count the kernel gave the code it is running
    JUPYTER_REPLY,  // the end of an execution: ok or not, and its count
    JUPYTER_INFO,   // the answer to kernel_info: the kernel is there; `text` is its banner
    JUPYTER_ASKS,   // the code waits for a line of input: `text` is the prompt
    JUPYTER_DONE,   // the answer to interrupt or shutdown
} JupyterEventKind;

typedef enum JupyterChannel {
    JUPYTER_SHELL,
    JUPYTER_IOPUB,
    JUPYTER_STDIN,
    JUPYTER_CONTROL,
    JUPYTER_CHANNELS,
} JupyterChannel;

typedef struct JupyterEvent {
    JupyterEventKind kind;
    JupyterChannel channel; // where it came from; set by jupyter_poll
    Str parent_id;
    Str state;
    Str text;
    Str output; // JSON
    bool is_stderr, ok, password, restart;
    i64 count; // -1 when the message has none
} JupyterEvent;

// What a message means. The strings are in the arena.
void jupyter_event(Arena *arena, const JupyterMsg *msg, JupyterEvent *out);

// The content of the requests a notebook makes.
Str jupyter_execute_content(Arena *arena, Str code, bool silent);
Str jupyter_input_content(Arena *arena, Str value);
Str jupyter_shutdown_content(Arena *arena, bool restart);

// --- the connections --------------------------------------------------------------------

typedef struct JupyterClient JupyterClient;

// Starts connecting to a kernel's four channels. `wake` is called from other threads when
// something arrived.
JupyterClient *jupyter_client_new(const JupyterConnection *c, void (*wake)(void *user), void *user);
void jupyter_client_free(JupyterClient *c);
// Sends a request on a channel once it is connected (before that it waits). `id` as in
// jupyter_message; may be NULL.
void jupyter_send(JupyterClient *c, JupyterChannel channel, const char *type, Str content,
                  char id[JUPYTER_ID_LEN + 1]);
// The next event from the kernel, on any channel; false when there is none now.
bool jupyter_poll(JupyterClient *c, Arena *arena, JupyterEvent *out);
// True once every channel has shaken hands.
bool jupyter_connected(const JupyterClient *c);
// Why the connection is no good ("" while it is): refused, closed, not a kernel.
const char *jupyter_failure(const JupyterClient *c);

#endif
