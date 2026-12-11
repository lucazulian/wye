// platform/socket: TCP sockets for the collaboration transport and database connections, and
// Unix-domain ones for a local database. Headless.
//
// Listening and accepting never block. Connecting resolves the name and waits
// for the other side on a thread of its own; the descriptor it yields goes to
// channel_open.
#ifndef WYE_SOCKET_H
#define WYE_SOCKET_H

#include "base/base.h"

// Listens on host (NULL: every interface) and port (0: any free one; *bound
// gets the one chosen). Returns a non-blocking descriptor, -1 on failure
// (see errno).
int socket_listen(const char *host, u16 port, u16 *bound);
// The next waiting connection, non-blocking, or -1 when there is none.
int socket_accept(int listen_fd);

typedef struct SocketConnect SocketConnect;

// Starts connecting. `wake` (may be NULL) is called from another thread when
// the attempt has ended one way or the other; that may still happen once just
// after socket_connect_cancel, so `user` must outlive the attempt.
SocketConnect *socket_connect(const char *host, u16 port, u32 timeout_ms, void (*wake)(void *user),
                              void *user);
// 0 while it is still trying; 1 with the descriptor in *fd; -1 when it failed.
// After 1 or -1 the handle is gone.
int socket_connect_poll(SocketConnect *c, int *fd);
// Gives up; the handle is gone.
void socket_connect_cancel(SocketConnect *c);

// Connects to a Unix-domain socket (a local PostgreSQL's "/tmp/.s.PGSQL.5432"). Returns a
// non-blocking descriptor, -1 on failure (see errno). Local, so it does not wait.
int socket_connect_unix(const char *path);
// Listens on a Unix-domain socket that only this user may connect to (mode 0600, made with a
// umask that allows nothing else). A socket left at that path by a process that is gone is
// replaced; one a live process answers on is not (errno EADDRINUSE). Non-blocking; -1 on failure.
int socket_listen_unix(const char *path);

// Two connected Unix-domain stream sockets, close-on-exec, blocking. False on failure (errno).
// One end serves a child's stdin and stdout (platform/process.h, process_start_on).
bool socket_pair(int fds[2]);

// An address of this machine that others on its network can use: the first
// IPv4 one that is not the loopback, or "127.0.0.1".
void socket_local_address(char *out, usize cap);

// Splits "host:port" or "[v6]:port". False when it is neither.
bool socket_parse_address(const char *text, char *host, usize host_cap, u16 *port);

#endif
