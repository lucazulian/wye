// collab/session: sharing a project. The protocol above the encrypted channel.
//
// One host, any number of guests, all talking to the host (through a relay,
// see collab/relay.h). The host offers its project's files; a guest opens one
// by receiving its base text and its history, and from then on operations
// flow both ways, the host passing each guest's on to the others. Saving,
// language servers and the files themselves stay on the host.
//
// Headless and driven from one thread: session_poll does the work, and what
// a guest must react to comes out of session_next_event. The host reaches
// the project through callbacks, so the same code serves the application, a
// host without a window (wye-host) and the tests.
#ifndef WYE_SESSION_H
#define WYE_SESSION_H

#include "base/base.h"
#include "base/str.h"
#include "collab/net.h"
#include "language/lsp.h"
#include "text/buffer.h"

#define SESSION_PROTOCOL 1
#define SESSION_HOST_REPLICA 1
#define SESSION_FIRST_GUEST 16 // replicas below are left to what came before phase 11
#define SESSION_MAX_FILES 100000
#define SESSION_MAX_PATH 2048
#define SESSION_NAME_MAX 64

typedef struct Session Session;

typedef struct SessionFile {
    Str path; // relative to the project, '/' separated
    bool is_dir;
} SessionFile;

// How a host reaches its project. Paths are those of session_set_files.
typedef struct SessionHostOps {
    void *user;
    // The buffer of a file, kept alive until `release`. NULL, with a reason in
    // error, when it cannot be opened.
    Buffer *(*open)(void *user, Str path, char *error, usize cap);
    void (*release)(void *user, Str path, Buffer *buf);
    bool (*save)(void *user, Str path, Buffer *buf, char *error, usize cap);
    // Whether the buffer has changes that are not on disk. May be NULL.
    bool (*dirty)(void *user, Str path, Buffer *buf);
    // The language server's view of the file, or NULL. May be NULL.
    LspDoc *(*lsp)(void *user, Str path, Buffer *buf);
} SessionHostOps;

typedef struct SessionConfig {
    bool host;
    Invitation invitation; // where the relay is, the room and its secret
    const char *password;  // of the relay, or NULL
    const char *name;      // shown to the others
    bool guests_read_only; // host: what a new guest may do
    const char *root;      // host: the project's folder (for places a language server names)
    SessionHostOps ops;    // host
    // Called from another thread when session_poll has something to do.
    void (*wake)(void *user);
    void *wake_user;
    // The relay is reached over these descriptors (taken over) rather than by connecting to the
    // invitation's address: wye-host --stdio, at the far end of ssh or docker exec. There is no
    // reconnecting: when they close, the session ends.
    bool link_fds;
    int link_read_fd, link_write_fd;
} SessionConfig;

typedef enum SessionState {
    SESSION_CONNECTING, // the first attempt
    SESSION_ONLINE,
    SESSION_OFFLINE, // lost; trying again by itself
    SESSION_ENDED,   // for good: see session_error
} SessionState;

Session *session_new(const SessionConfig *config);
// Buffers handed to a guest stay with their owner, cut off.
void session_free(Session *s);
void session_poll(Session *s);
SessionState session_state(const Session *s);
// Why the session is offline or ended; "" otherwise.
const char *session_error(const Session *s);
bool session_is_host(const Session *s);
// This side's replica: 0 for a guest that has not been welcomed yet.
u32 session_replica(const Session *s);
// Changes whenever something a person might see has: redraw.
u64 session_revision(const Session *s);

// --- who is there ----------------------------------------------------------------

typedef struct Participant {
    u32 replica;
    char name[SESSION_NAME_MAX];
    bool host, self, online, read_only;
    char path[SESSION_MAX_PATH]; // the file they are looking at, or ""
    u32 following;               // replica they follow, or 0
} Participant;

u32 session_participants(const Session *s, const Participant **out);
// Tells the others where this side is.
void session_set_location(Session *s, Str path, u32 following);
// Host: what a guest may do, from now on.
void session_set_read_only(Session *s, u32 replica, bool read_only);
// Guest: whether the host lets it edit.
bool session_read_only(const Session *s);

// --- files -----------------------------------------------------------------------

// Host: the project's files, again whenever they change. The list is copied.
void session_set_files(Session *s, const SessionFile *files, u32 count, bool truncated);
// Host: a buffer handed out by `open` is going away now (its document is
// being closed): guests are told, and `release` is not called for it.
void session_forget_buffer(Session *s, Buffer *buf);
// Host: whether guests hold this buffer.
bool session_shares_buffer(const Session *s, const Buffer *buf);
// Guest: the host's files as last received. Valid until the next session_poll.
u32 session_files(const Session *s, const SessionFile **out, bool *truncated);
u64 session_files_revision(const Session *s);

// --- a guest's buffers -----------------------------------------------------------

typedef enum SessionLspKind { SLSP_HOVER = 1, SLSP_DEFINITION, SLSP_COMPLETION } SessionLspKind;

typedef struct SessionLocation {
    Str path; // relative when in_project
    bool in_project;
    LspPos pos;
} SessionLocation;

typedef struct SessionCompletion {
    Str label, detail, filter, sort, insert;
    u32 kind;
    bool snippet;
    u32 before, after; // bytes around the place asked about that the item replaces
} SessionCompletion;

typedef struct SessionDiagnostic {
    Anchor start, end;
    u8 severity; // LspSeverity
    Str message;
} SessionDiagnostic;

typedef enum SessionEventKind {
    SEV_OPENED,      // buf is the caller's from now on (see session_close)
    SEV_OPEN_FAILED, // message says why
    SEV_SAVED,       // ok, or message says why not
    SEV_GONE,        // the host no longer has this buffer: it is cut off
    SEV_LSP,         // the answer to session_lsp_request
    SEV_DIAGNOSTICS, // session_diagnostics(buf) changed
} SessionEventKind;

typedef struct SessionEvent {
    SessionEventKind kind;
    u64 request;
    Buffer *buf;
    Str path, message;
    bool ok;
    SessionLspKind lsp;
    Str text; // hover
    SessionLocation *locations;
    SessionCompletion *items;
    u32 count;
    bool incomplete;
} SessionEvent;

// The next event; its strings are valid until the following call.
bool session_next_event(Session *s, SessionEvent *ev);

// Asks the host for a file. Returns a request number, answered by SEV_OPENED
// or SEV_OPEN_FAILED. Opening a file twice gives two independent replicas of
// nothing useful: callers keep one buffer per path.
u64 session_open(Session *s, Str path);
// The guest is done with a buffer it was handed; the buffer is not freed.
void session_close(Session *s, Buffer *buf);
u64 session_save(Session *s, Buffer *buf);
// Whether the host's file has unsaved changes.
bool session_buffer_dirty(const Session *s, const Buffer *buf);
// False once the host no longer follows the buffer.
bool session_buffer_attached(const Session *s, const Buffer *buf);
// 0 when it cannot be asked now.
u64 session_lsp_request(Session *s, Buffer *buf, SessionLspKind kind, u32 offset, char trigger);
u32 session_diagnostics(const Session *s, const Buffer *buf, const SessionDiagnostic **out);

// --- for tests -------------------------------------------------------------------

// Cuts the connection as a network failure would; the session reconnects.
void session_debug_drop(Session *s);
// Handles one decrypted message as if a peer had sent it (fuzzing). For a
// host, the peer is a guest that has been welcomed.
void session_debug_message(Session *s, const u8 *data, usize len);
// A session with no network at all, for the same purpose.
Session *session_debug_new(const SessionConfig *config);
// Shortens the wait between attempts to reconnect.
void session_debug_fast_retry(Session *s);

#endif
