// collab/remote: a folder on another machine or in a container, edited from this window.
//
// The far side runs `wye-host --stdio FOLDER` (collab/hosting.h, ProjectHost), started by ssh
// or by `docker exec -i`: its stdin and stdout are the transport. This side starts a relay of
// its own on 127.0.0.1, hands it one end of a socketpair whose other end is the transport's
// stdin and stdout, writes the invitation (room and secret) as the first line the far side
// reads, and then joins the room as a guest, as File > Join does. Files, saving and language
// servers are the far side's; terminals are opened through the same program (ssh -t, docker
// exec -it). Nothing secret is on a command line.
//
// Targets, as typed:
//   ssh://[user@]host[:port][/path]    the path from / ; /~/path from the home folder
//   [user@]host:path                   as scp writes it; a relative path is from the home
//   docker://container[/path]          a running container, by name or id
// A host may be an alias of ~/.ssh/config. Without a path the folder is the home (ssh) or
// the container's working directory.
#ifndef WYE_REMOTE_H
#define WYE_REMOTE_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "collab/net.h"

typedef enum RemoteKind { REMOTE_SSH, REMOTE_DOCKER } RemoteKind;

typedef struct RemoteTarget {
    RemoteKind kind;
    char user[64];   // ssh; "" for ssh's own choice
    char host[256];  // ssh: the host or an alias; docker: the container
    u16 port;        // ssh; 0 for ssh's own choice
    char path[1024]; // the folder on the far side; "~/x" from the home; "." for the default
} RemoteTarget;

// False, with a reason, for text that is none of the forms above (taken as it is: a space at
// either end is part of it). Names that could be taken
// for options (a leading '-') and control characters are refused.
bool remote_parse(Str text, RemoteTarget *out, const char **why);
// ssh://user@host:port/path or docker://container/path, as remote_parse reads it back.
void remote_format(const RemoteTarget *t, char *out, usize cap);
// What the window and the status bar call it: "host:path" or "container:path".
void remote_label(const RemoteTarget *t, char *out, usize cap);

typedef struct RemoteConfig {
    const char *ssh;          // the program; "ssh"
    const char *docker;       // "docker"
    const char *host_command; // on the far side; "wye-host"
    bool servers;             // language servers run on the far side
} RemoteConfig;

// Text for a POSIX shell, in single quotes; a leading "~/" stays outside them so that the
// far side's shell expands it.
Str remote_shell_quote(Arena *arena, Str s);
// The transport that runs wye-host --stdio on the far side. NULL-terminated, in arena.
char **remote_host_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c);
// Asks the far side which Python the folder uses: runs wye-host --python-env there, which
// prints one answer as JSON (workspace/python_env.h) and ends. `interpreter` is the person's
// own choice, "" for none.
char **remote_python_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c, bool trusted,
                          const char *interpreter);
// A shell in the folder for a terminal tab: a login shell, or one that runs `command`.
char **remote_shell_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c, Str command);

typedef enum RemoteState {
    REMOTE_STARTING, // the transport is logging in, or wye-host has not said hello yet
    REMOTE_READY,    // the far side is there: join with the invitation
    REMOTE_ENDED,    // the transport ended; the reason is its last line of errors
} RemoteState;

typedef struct RemoteLink RemoteLink;

// Starts the relay and the transport; *inv is what the guest joins with. The transport's
// errors go to log_path. NULL, with a reason, when either cannot be started.
RemoteLink *remote_start(const RemoteTarget *t, const RemoteConfig *c, const char *log_path,
                         Invitation *inv, char *error, usize cap);
// Never blocks. *why is filled once it has ended.
RemoteState remote_poll(RemoteLink *l, char *why, usize cap);
// Why a transport ended: the last line it wrote to its errors, else its exit status (-1 when a
// signal ended it).
void remote_reason(Str log, int code, char *why, usize cap);
// Ends the transport (and so the far side) and the relay.
void remote_stop(RemoteLink *l);

// The far side: the first line of stdin, the invitation the near side wrote. Reads one byte at
// a time so that nothing after the line is taken from the stream. False when it is not one.
bool remote_read_invitation(int fd, Invitation *inv);

#endif
