#include "db/db.h"

#include "base/array.h"
#include "base/secret.h"
#include "db/mysql.h"
#include "db/sqlite.h"
#include "db/tds.h"
#include "net/spawn.h"
#include "platform/os.h"
#include "platform/socket.h"
#include "platform/tls.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct DbReq {
    char kind; // 'r' run, 'f' fetch, 'x' finish, 'c' cancel
    u64 id;
    PgQuery q; // strings in arena
    Arena *arena;
} DbReq;
typedef Array(DbReq) DbReqs;

// Parameters the server reports, copied out for the main thread.
static const char *const k_params[] = {
    "server_version", "server_encoding",       "TimeZone",
    "is_superuser",   "session_authorization", "default_transaction_read_only",
    "in_hot_standby"};

struct DbConn {
    pthread_mutex_t mutex;
    // Shared, under the mutex.
    bool closed;      // db_close was called
    bool thread_done; // the thread has let go of everything; the last of the two frees
    bool ready;
    DbReqs requests;
    Array(PgEvent) events;
    char params[ARRAY_LEN(k_params)][128];
    u64 next_id;
    void (*wake)(void *user);
    void *user;
    int pipe_r, pipe_w; // a byte on the pipe wakes the thread

    // The thread's own.
    char host[256], tls_host[256], database[2048], user_name[128], app[64], rootcert[1024];
    char program[1024];
    DbConnect opt;
    const DbSessionOps *ops;
    // Handed to the session, then wiped; kept for MySQL, whose cancel is a second session.
    char *password;
    usize password_len;
};

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static u32 g_threads;
static char g_sqlite_program[1024] = "sqlite3";

void db_set_sqlite_program(const char *path) {
    snprintf(g_sqlite_program, sizeof g_sqlite_program, "%s", path && *path ? path : "sqlite3");
}

static const DbSessionOps *ops_of(SqlDialect d) {
    switch (d) {
    case SQL_POSTGRES:
        return &k_pg_session;
    case SQL_MYSQL:
        return &k_mysql_session;
    case SQL_SQLSERVER:
        return &k_tds_session;
    case SQL_SQLITE:
        return &k_sqlite_session;
    default:
        return NULL;
    }
}

static u16 default_port(SqlDialect d) {
    return d == SQL_MYSQL ? 3306 : d == SQL_SQLSERVER ? 1433 : 5432;
}

// --- the thread's input and output -------------------------------------------------------

static void free_req(DbReq *r) {
    if (r->arena) arena_free(r->arena);
    r->arena = NULL;
}

static void forget_password(DbConn *c) {
    if (!c->password) return;
    crypto_wipe(c->password, c->password_len);
    free(c->password);
    c->password = NULL;
    c->password_len = 0;
}

static void conn_free(DbConn *c) {
    for (usize i = 0; i < c->requests.len; i++) free_req(&c->requests.items[i]);
    array_free(&c->requests);
    for (usize i = 0; i < c->events.len; i++) pg_event_free(&c->events.items[i]);
    array_free(&c->events);
    forget_password(c);
    close(c->pipe_r);
    close(c->pipe_w);
    pthread_mutex_destroy(&c->mutex);
    free(c);
}

static void nudge(DbConn *c) {
    u8 b = 1;
    ssize_t n = write(c->pipe_w, &b, 1); // a full pipe already holds a wake-up
    UNUSED(n);
}

static void drain(int fd) {
    u8 buf[64];
    while (read(fd, buf, sizeof buf) > 0) {
    }
}

static bool is_closed(DbConn *c) {
    pthread_mutex_lock(&c->mutex);
    bool closed = c->closed;
    pthread_mutex_unlock(&c->mutex);
    return closed;
}

// Hands the session's events and parameters to the main thread.
static void deliver(DbConn *c, void *s) {
    PgEvent e;
    bool any = false;
    pthread_mutex_lock(&c->mutex);
    while (c->ops->next_event(s, &e)) {
        if (c->closed) {
            pg_event_free(&e);
            continue;
        }
        if (e.kind == PG_EV_CONNECTED) c->ready = true;
        if (e.kind == PG_EV_LOST || e.kind == PG_EV_FAILED) c->ready = false;
        array_push(&c->events, e);
        any = true;
    }
    for (u32 i = 0; i < ARRAY_LEN(k_params); i++) {
        Str v = c->ops->parameter(s, k_params[i]);
        snprintf(c->params[i], sizeof c->params[i], "%.*s", (int)MIN(v.len, 127), v.ptr);
    }
    // Called with the mutex held, so db_close cannot return between the check and the call.
    if (any && !c->closed && c->wake) c->wake(c->user);
    pthread_mutex_unlock(&c->mutex);
}

// --- connecting ------------------------------------------------------------------------

// A socket, or the pipes of a program (sqlite3).
typedef struct Link {
    int fd;     // read from: the socket, or the program's stdout
    int out_fd; // written to: the socket again, or the program's stdin
    int err_fd; // the program's stderr; -1 for a socket
    pid_t pid;  // the program; 0 for a socket
    Tls *tls;
} Link;

static const Link k_no_link = {-1, -1, -1, 0, NULL};

static void link_close(Link *l) {
    if (l->tls) tls_free(l->tls);
    if (l->out_fd >= 0 && l->out_fd != l->fd) close(l->out_fd);
    if (l->fd >= 0) close(l->fd);
    if (l->err_fd >= 0) close(l->err_fd);
    if (l->pid > 0) ai_reap(l->pid, 500);
    *l = k_no_link;
}

// Waits for the descriptor (and the wake pipe, when given). 1 ready, 0 timed out, -1 when the
// connection was closed meanwhile.
static int wait_fd(DbConn *c, int fd, short events, u64 deadline_ns, bool watch_close) {
    for (;;) {
        u64 now = os_now_ns();
        if (now >= deadline_ns) return 0;
        struct pollfd p[2] = {{fd, events, 0}, {c->pipe_r, POLLIN, 0}};
        int ms = (int)MIN((deadline_ns - now) / 1000000 + 1, 1000);
        int n = poll(p, watch_close ? 2 : 1, ms);
        if (n < 0 && errno != EINTR) return 0;
        if (watch_close && n > 0 && (p[1].revents & POLLIN)) {
            drain(c->pipe_r);
            if (is_closed(c)) return -1;
        }
        if (n > 0 && p[0].revents) return 1;
    }
}

static bool send_plain(DbConn *c, int fd, const u8 *data, usize len, u64 deadline) {
    while (len) {
        ssize_t n = send(fd, data, len, 0);
        if (n > 0) {
            data += n;
            len -= (usize)n;
            continue;
        }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
        if (wait_fd(c, fd, POLLOUT, deadline, false) != 1) return false;
    }
    return true;
}

static int open_fd(DbConn *c, u64 deadline, char *why, usize cap) {
    const DbConnect *o = &c->opt;
    if (o->host[0] == '/') {
        if (o->driver == SQL_SQLSERVER) {
            snprintf(why, cap, "SQL Server is reached over TCP: give a host name, not a path");
            return -1;
        }
        // A local server's socket: PostgreSQL names a folder (as libpq does), MySQL the file.
        char path[1100];
        if (o->driver == SQL_POSTGRES)
            snprintf(path, sizeof path, "%s/.s.PGSQL.%u", o->host, (unsigned)o->port);
        else
            snprintf(path, sizeof path, "%s", o->host);
        int fd = socket_connect_unix(path);
        if (fd < 0) snprintf(why, cap, "cannot connect to %s: %s", path, strerror(errno));
        return fd;
    }
    u32 timeout = (u32)MIN((deadline - os_now_ns()) / 1000000, 600000);
    SocketConnect *sc = socket_connect(o->host, o->port, timeout, NULL, NULL);
    if (!sc) {
        snprintf(why, cap, "cannot connect to %s:%u", o->host, (unsigned)o->port);
        return -1;
    }
    for (;;) {
        int fd;
        int r = socket_connect_poll(sc, &fd);
        if (r == 1) return fd;
        if (r < 0) {
            snprintf(why, cap,
                     "cannot connect to %s:%u (the name is unknown, nothing listens "
                     "there, or it did not answer in time)",
                     o->host, (unsigned)o->port);
            return -1;
        }
        if (is_closed(c) || os_now_ns() > deadline + 1000000000ull) {
            socket_connect_cancel(sc);
            snprintf(why, cap, "connecting was given up");
            return -1;
        }
        // The attempt has no wake-up of its own here (it could outlive this thread), so look
        // again often.
        struct pollfd p = {c->pipe_r, POLLIN, 0};
        if (poll(&p, 1, 20) > 0) drain(c->pipe_r);
        if (is_closed(c)) {
            socket_connect_cancel(sc);
            snprintf(why, cap, "connecting was given up");
            return -1;
        }
    }
}

// The checks sslmode asks of the server's certificate, as libpq means them.
static TlsClientOptions tls_options(const DbConnect *o) {
    TlsClientOptions to = {0};
    bool rootcert = o->sslrootcert && o->sslrootcert[0];
    // libpq: "require" with a root certificate file behaves as "verify-ca".
    to.verify = o->sslmode == DB_SSL_VERIFY_FULL             ? TLS_VERIFY_FULL
                : o->sslmode == DB_SSL_VERIFY_CA             ? TLS_VERIFY_CA
                : (o->sslmode == DB_SSL_REQUIRE && rootcert) ? TLS_VERIFY_CA
                                                             : TLS_VERIFY_NONE;
    to.host = o->tls_host && o->tls_host[0] ? o->tls_host : o->host;
    to.root_cert = rootcert ? o->sslrootcert : NULL;
    return to;
}

// Runs a handshake on the descriptor to its end.
static bool handshake(DbConn *c, Link *l, u64 deadline, char *why, usize cap) {
    for (;;) {
        TlsStatus st = tls_handshake(l->tls);
        if (st == TLS_OK) return true;
        if (st == TLS_FAILED || st == TLS_CLOSED) {
            snprintf(why, cap, "TLS: %s",
                     st == TLS_CLOSED ? "the server closed the connection" : tls_error(l->tls));
            return false;
        }
        int w = wait_fd(c, l->fd, st == TLS_WANT_WRITE ? POLLOUT : POLLIN, deadline, true);
        if (w != 1) {
            snprintf(why, cap, w < 0 ? "connecting was given up" : "TLS: the handshake timed out");
            return false;
        }
    }
}

// PostgreSQL's SSLRequest, then TLS if the server agrees. False with a reason when sslmode
// cannot be met.
static bool negotiate(DbConn *c, Link *l, u64 deadline, char *why, usize cap) {
    const DbConnect *o = &c->opt;
    if (o->sslmode == DB_SSL_DISABLE || o->host[0] == '/') return true; // libpq: no TLS locally
    ByteBuf req = {0};
    pg_msg_ssl_request(&req);
    bool sent = send_plain(c, l->fd, req.items, req.len, deadline);
    array_free(&req);
    if (!sent) {
        snprintf(why, cap, "the server closed the connection");
        return false;
    }
    // Exactly one byte: anything after an 'S' before the handshake would come from someone in
    // between, not from the server, and is refused below.
    u8 answer = 0;
    for (;;) {
        ssize_t n = recv(l->fd, &answer, 1, 0);
        if (n == 1) break;
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            snprintf(why, cap, "the server closed the connection when asked for TLS");
            return false;
        }
        int w = wait_fd(c, l->fd, POLLIN, deadline, true);
        if (w != 1) {
            snprintf(why, cap,
                     w < 0 ? "connecting was given up"
                           : "the server did not answer the request for TLS");
            return false;
        }
    }
    if (answer == 'N') {
        if (o->sslmode >= DB_SSL_REQUIRE) {
            snprintf(why, cap, "the server does not accept TLS, and sslmode is \"%s\"",
                     db_ssl_mode_name(o->sslmode));
            return false;
        }
        return true;
    }
    if (answer != 'S') {
        snprintf(why, cap,
                 "the server answered the request for TLS with something else (it "
                 "may not be PostgreSQL, or be older than 7.4)");
        return false;
    }
    u8 extra;
    ssize_t peek = recv(l->fd, &extra, 1, MSG_PEEK | MSG_DONTWAIT);
    if (peek > 0) {
        snprintf(why, cap,
                 "unexpected bytes arrived before the TLS handshake: refused, as "
                 "someone between Wye and the server may have sent them");
        return false;
    }
    TlsClientOptions to = tls_options(o);
    char err[256];
    l->tls = tls_client(l->fd, &to, err, sizeof err);
    if (!l->tls) {
        snprintf(why, cap, "TLS: %s", err);
        return false;
    }
    return handshake(c, l, deadline, why, cap);
}

static void nonblocking(int fd) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

// The sqlite3 program on the file: its own settings file is not read (it could change the
// output's mode), and safe mode refuses what reaches outside the database (.shell, ATTACH,
// writefile()...).
static bool spawn_sqlite(DbConn *c, Link *l, char *why, usize cap) {
    const DbConnect *o = &c->opt;
    if (o->database[0] != '/') {
        snprintf(why, cap, "the SQLite file must be given as an absolute path");
        return false;
    }
    char *argv[10];
    u32 n = 0;
    argv[n++] = c->program;
    argv[n++] = "-safe";
    argv[n++] = "-batch";
    argv[n++] = "-init";
    argv[n++] = "/dev/null";
    if (o->read_only) argv[n++] = "-readonly";
    argv[n++] = (char *)o->database;
    argv[n] = NULL;
    AiChild child;
    if (!ai_spawn(&(AiSpawn){.argv = argv, .pipe_stderr = true}, &child)) {
        snprintf(why, cap, "cannot run %s: %s", c->program,
                 errno == ENOENT ? "it is not installed (or not on the PATH)" : strerror(errno));
        return false;
    }
    nonblocking(child.in_fd);
    nonblocking(child.out_fd);
    nonblocking(child.err_fd);
    *l = (Link){child.out_fd, child.in_fd, child.err_fd, child.pid, NULL};
    os_child_named(child.pid, "sqlite3");
    return true;
}

static bool link_open(DbConn *c, Link *l, u32 timeout_ms, char *why, usize cap) {
    *l = k_no_link;
    if (c->opt.driver == SQL_SQLITE) return spawn_sqlite(c, l, why, cap);
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    l->fd = l->out_fd = open_fd(c, deadline, why, cap);
    if (l->fd < 0) return false;
    if (c->opt.driver == SQL_POSTGRES && !negotiate(c, l, deadline, why, cap)) {
        link_close(l);
        return false;
    }
    return true;
}

// --- the session's input and output ----------------------------------------------------

// Writes what it can without waiting. False when the connection broke.
static bool link_write(DbConn *c, Link *l, void *s, bool *want_out) {
    *want_out = false;
    for (;;) {
        Str out = c->ops->out(s);
        if (!out.len) return true;
        if (l->tls) {
            usize sent = 0;
            TlsStatus st = tls_write(l->tls, out.ptr, out.len, &sent);
            if (st == TLS_OK) {
                c->ops->sent(s, sent);
                continue;
            }
            if (st == TLS_WANT_WRITE || st == TLS_WANT_READ) {
                *want_out = st == TLS_WANT_WRITE;
                return true;
            }
            return false;
        }
        ssize_t n = l->pid ? write(l->out_fd, out.ptr, out.len) : send(l->fd, out.ptr, out.len, 0);
        if (n > 0) {
            c->ops->sent(s, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            *want_out = true;
            return true;
        }
        return false;
    }
}

// A program's stderr, read before its stdout: what it wrote there about a statement is then
// in the session before the output that follows the statement.
static void read_err(DbConn *c, Link *l, void *s) {
    if (l->err_fd < 0) return;
    u8 buf[KB(16)];
    for (;;) {
        ssize_t n = read(l->err_fd, buf, sizeof buf);
        if (n <= 0) return;
        if (c->ops->feed_err) c->ops->feed_err(s, buf, (usize)n);
    }
}

// Reads what is there. False at the end of the stream (why says how it ended).
static bool link_read(DbConn *c, Link *l, void *s, bool *want_out, char *why, usize cap) {
    u8 buf[KB(64)];
    for (;;) {
        PgState state = c->ops->state(s);
        if (state == PG_FAILED || state == PG_CLOSED) return true;
        if (l->tls) {
            usize got = 0;
            TlsStatus st = tls_read(l->tls, buf, sizeof buf, &got);
            if (st == TLS_OK) {
                c->ops->feed(s, buf, got);
                continue;
            }
            if (st == TLS_WANT_READ) return true;
            if (st == TLS_WANT_WRITE) {
                *want_out = true;
                return true;
            }
            snprintf(why, cap, "%s",
                     st == TLS_CLOSED ? "the server closed the connection" : tls_error(l->tls));
            return false;
        }
        ssize_t n = l->pid ? read(l->fd, buf, sizeof buf) : recv(l->fd, buf, sizeof buf, 0);
        read_err(c, l, s);
        if (n > 0) {
            c->ops->feed(s, buf, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return true;
        if (l->pid)
            snprintf(why, cap, "%s", n == 0 ? "the sqlite3 program ended" : strerror(errno));
        else
            snprintf(why, cap, "%s", n == 0 ? "the server closed the connection" : strerror(errno));
        return false;
    }
}

// Waits until everything the session wrote is sent.
static bool flush_all(DbConn *c, Link *l, void *s, u64 deadline) {
    bool want_out = false;
    while (c->ops->out(s).len) {
        if (!link_write(c, l, s, &want_out)) return false;
        if (want_out && wait_fd(c, l->fd, POLLOUT, deadline, true) != 1) return false;
    }
    return true;
}

// The handshake carried inside the protocol's messages (TDS's PRELOGIN): the session wraps
// what TLS writes and unwraps what the server answers.
static bool wrapped_handshake(DbConn *c, Link *l, void *s, u64 deadline, char *why, usize cap) {
    TlsClientOptions to = tls_options(&c->opt);
    char err[256];
    // l->tls stays NULL until the handshake is over: the session's packets that carry it go on
    // the socket as they are.
    Tls *tls = tls_client_mem(&to, err, sizeof err);
    if (!tls) {
        snprintf(why, cap, "TLS: %s", err);
        return false;
    }
    u8 buf[KB(16)];
    for (;;) {
        TlsStatus st = tls_handshake(tls);
        usize n;
        while ((n = tls_mem_take(tls, buf, sizeof buf)) > 0) c->ops->tls_out(s, buf, n);
        if (!flush_all(c, l, s, deadline)) {
            snprintf(why, cap, "TLS: the connection broke during the handshake");
            break;
        }
        if (st == TLS_OK) {
            if (!tls_mem_attach(tls, l->fd)) {
                snprintf(why, cap, "TLS: the server sent more than the handshake");
                break;
            }
            l->tls = tls;
            return true;
        }
        if (st != TLS_WANT_READ && st != TLS_WANT_WRITE) {
            snprintf(why, cap, "TLS: %s", tls_error(tls));
            break;
        }
        // Server bytes the session has unwrapped, or more from the socket until it has some.
        bool fed = false;
        while (!fed) {
            n = c->ops->tls_in(s, buf, sizeof buf);
            if (n) {
                tls_mem_put(tls, buf, n);
                fed = true;
                continue;
            }
            PgState state = c->ops->state(s);
            if (state == PG_FAILED || state == PG_CLOSED) {
                snprintf(why, cap, "TLS: the server refused the handshake");
                tls_free(tls);
                return false;
            }
            int w = wait_fd(c, l->fd, POLLIN, deadline, true);
            if (w != 1) {
                snprintf(why, cap,
                         w < 0 ? "connecting was given up" : "TLS: the handshake timed out");
                tls_free(tls);
                return false;
            }
            ssize_t got = recv(l->fd, buf, sizeof buf, 0);
            if (got > 0) {
                c->ops->feed(s, buf, (usize)got);
            } else if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                snprintf(why, cap, "TLS: the server closed the connection during the handshake");
                tls_free(tls);
                return false;
            }
        }
    }
    tls_free(tls);
    return false;
}

// TLS the session asks for in its own messages, once what it wrote before is sent. Returns
// whether it ran a handshake: the session has then written what comes after it.
static bool start_tls(DbConn *c, Link *l, void *s) {
    DbTlsWant want = c->ops->tls_wanted ? c->ops->tls_wanted(s) : DB_TLS_NONE;
    if (want == DB_TLS_NONE || c->ops->out(s).len) return false;
    u32 timeout = c->opt.connect_timeout_ms ? c->opt.connect_timeout_ms : 10000;
    u64 deadline = os_now_ns() + (u64)timeout * 1000000ull;
    char why[300] = "";
    bool ok;
    if (want == DB_TLS_WRAPPED) {
        ok = wrapped_handshake(c, l, s, deadline, why, sizeof why);
    } else {
        TlsClientOptions to = tls_options(&c->opt);
        char err[256];
        l->tls = tls_client(l->fd, &to, err, sizeof err);
        if (!l->tls) snprintf(why, sizeof why, "TLS: %s", err);
        ok = l->tls && handshake(c, l, deadline, why, sizeof why);
    }
    c->ops->tls_done(s, ok, why);
    return true;
}

// --- cancelling ------------------------------------------------------------------------

// A CancelRequest on a connection of its own; the server closes it when done.
static void cancel_pg(DbConn *c, PgConn *pg, bool tls) {
    u32 pid;
    u8 secret[256];
    usize secret_len;
    if (!pg_conn_cancel_key(pg, &pid, secret, &secret_len)) return;
    Link l;
    char why[256];
    DbSslMode mode = c->opt.sslmode;
    if (!tls) c->opt.sslmode = DB_SSL_DISABLE; // as the first one went
    bool ok = link_open(c, &l, 5000, why, sizeof why);
    c->opt.sslmode = mode;
    if (!ok) return;
    ByteBuf msg = {0};
    pg_msg_cancel(&msg, pid, (Str){(const char *)secret, secret_len});
    u64 deadline = os_now_ns() + 3000000000ull;
    usize done = 0;
    while (done < msg.len && os_now_ns() < deadline) {
        if (l.tls) {
            usize sent = 0;
            TlsStatus st = tls_write(l.tls, msg.items + done, msg.len - done, &sent);
            if (st == TLS_OK) {
                done += sent;
                continue;
            }
            if (st != TLS_WANT_READ && st != TLS_WANT_WRITE) break;
            wait_fd(c, l.fd, st == TLS_WANT_WRITE ? POLLOUT : POLLIN, deadline, false);
        } else {
            if (!send_plain(c, l.fd, msg.items + done, msg.len - done, deadline)) break;
            done = msg.len;
        }
    }
    // Waiting for the server to hang up makes sure the request was read before this
    // connection's next statement could be the one it stops.
    if (done == msg.len) {
        u8 b[64];
        while (os_now_ns() < deadline) {
            if (wait_fd(c, l.fd, POLLIN, deadline, false) != 1) break;
            if (l.tls) {
                usize got;
                TlsStatus st = tls_read(l.tls, b, sizeof b, &got);
                if (st == TLS_CLOSED || st == TLS_FAILED) break;
            } else {
                ssize_t n = recv(l.fd, b, sizeof b, 0);
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) break;
            }
        }
    }
    array_free(&msg);
    crypto_wipe(secret, sizeof secret);
    link_close(&l);
}

// MySQL's KILL QUERY, from a second session of the same user, waited for up to 5 s.
static void cancel_mysql(DbConn *c, void *s) {
    Str id = c->ops->parameter(s, "connection_id");
    if (!id.len) return;
    char sql[64];
    snprintf(sql, sizeof sql, "KILL QUERY %.*s", (int)MIN(id.len, 20), id.ptr);
    Link l;
    char why[256];
    if (!link_open(c, &l, 5000, why, sizeof why)) return;
    DbSessionOptions so = {.host = c->opt.host,
                           .user = c->opt.user,
                           .database = c->opt.database,
                           .application_name = c->opt.application_name,
                           .sslmode = c->opt.sslmode};
    char *password = NULL;
    if (c->password) {
        password = malloc(c->password_len + 1);
        ASSERT(password);
        memcpy(password, c->password, c->password_len + 1);
    }
    void *side = c->ops->open(&so, password, c->password_len);
    free(password); // wiped by open
    c->ops->start(side);
    u64 deadline = os_now_ns() + 5000000000ull;
    bool asked = false, over = false;
    while (!over && os_now_ns() < deadline) {
        bool want_out;
        if (!link_write(c, &l, side, &want_out)) break;
        start_tls(c, &l, side);
        PgEvent e;
        while (c->ops->next_event(side, &e)) {
            if (e.kind == PG_EV_CONNECTED && !asked) {
                c->ops->run(side, 1, &(PgQuery){.sql = str_from_cstr(sql)});
                asked = true;
            }
            if (e.kind == PG_EV_DONE || e.kind == PG_EV_FAILED || e.kind == PG_EV_LOST) over = true;
            pg_event_free(&e);
        }
        if (over || c->ops->out(side).len) continue;
        if (wait_fd(c, l.fd, POLLIN, deadline, false) != 1) break;
        char lost[64];
        if (!link_read(c, &l, side, &want_out, lost, sizeof lost)) break;
    }
    c->ops->terminate(side);
    bool want_out;
    link_write(c, &l, side, &want_out);
    c->ops->free(side);
    link_close(&l);
}

static void cancel(DbConn *c, Link *l, void *s) {
    if (c->ops->state(s) != PG_BUSY) return;
    if (c->ops->cancel) {
        c->ops->cancel(s);
        return;
    }
    switch (c->opt.driver) {
    case SQL_POSTGRES:
        cancel_pg(c, s, l->tls != NULL);
        break;
    case SQL_MYSQL:
        cancel_mysql(c, s);
        break;
    case SQL_SQLITE:
        // sqlite3 stops the statement, and ends when reading from a pipe.
        if (l->pid > 0) kill(l->pid, SIGINT);
        break;
    default:
        break;
    }
}

// --- the thread ------------------------------------------------------------------------

static void take_requests(DbConn *c, Link *l, void *s, bool *closed) {
    pthread_mutex_lock(&c->mutex);
    *closed = c->closed;
    DbReqs mine = c->requests;
    memset(&c->requests, 0, sizeof c->requests);
    pthread_mutex_unlock(&c->mutex);
    for (usize i = 0; i < mine.len; i++) {
        DbReq *r = &mine.items[i];
        if (!*closed) {
            switch (r->kind) {
            case 'r':
                c->ops->run(s, r->id, &r->q);
                break;
            case 'f':
                c->ops->fetch(s, r->id);
                break;
            case 'x':
                c->ops->finish(s, r->id);
                break;
            case 'c':
                cancel(c, l, s);
                break;
            default:
                break;
            }
        }
        free_req(r);
    }
    array_free(&mine);
}

// The session's own life on an open link, until it fails, ends, or is closed.
static void serve(DbConn *c, Link *l, void *s) {
    bool want_out = false;
    for (;;) {
        bool closed;
        take_requests(c, l, s, &closed);
        if (closed) {
            // Politely, but without waiting long for a server that does not read.
            c->ops->terminate(s);
            u64 deadline = os_now_ns() + 200000000ull;
            while (c->ops->out(s).len && os_now_ns() < deadline) {
                if (!link_write(c, l, s, &want_out)) break;
                if (want_out) wait_fd(c, l->out_fd, POLLOUT, deadline, false);
            }
            return;
        }
        if (!link_write(c, l, s, &want_out)) c->ops->eof(s, "the connection broke");
        if (start_tls(c, l, s)) continue;
        deliver(c, s);
        PgState st = c->ops->state(s);
        if (st == PG_FAILED || st == PG_CLOSED) return;
        int ms = -1;
        u64 deadline = c->ops->deadline(s);
        if (deadline) {
            u64 now = os_now_ns();
            ms = deadline > now ? (int)MIN((deadline - now) / 1000000 + 1, 60000) : 0;
        }
        if (l->tls && tls_pending(l->tls)) ms = 0;
        // The socket (or stdout), the wake pipe, then stdin and stderr when they are apart.
        struct pollfd p[4] = {{l->fd, POLLIN, 0}, {c->pipe_r, POLLIN, 0}};
        nfds_t count = 2;
        if (l->out_fd == l->fd) {
            if (want_out) p[0].events |= POLLOUT;
        } else if (want_out) {
            p[count++] = (struct pollfd){l->out_fd, POLLOUT, 0};
        }
        if (l->err_fd >= 0) p[count++] = (struct pollfd){l->err_fd, POLLIN, 0};
        int n = poll(p, count, ms);
        if (n < 0 && errno != EINTR) {
            c->ops->eof(s, strerror(errno));
        } else {
            if (p[1].revents & POLLIN) drain(c->pipe_r);
            read_err(c, l, s);
            if (n == 0 || (p[0].revents) || (l->tls && tls_pending(l->tls))) {
                char lost[300] = "";
                if (!link_read(c, l, s, &want_out, lost, sizeof lost)) c->ops->eof(s, lost);
            }
        }
        c->ops->tick(s, os_now_ns());
    }
}

static void *conn_thread(void *arg) {
    DbConn *c = arg;
    char why[400] = "";
    Link l;
    u32 timeout = c->opt.connect_timeout_ms ? c->opt.connect_timeout_ms : 10000;
    bool linked = link_open(c, &l, timeout, why, sizeof why);
    DbSessionOptions so = {.host = c->opt.host,
                           .user = c->opt.user,
                           .database = c->opt.database,
                           .application_name = c->opt.application_name,
                           .sslmode = c->opt.sslmode,
                           .read_only = c->opt.read_only,
                           .encrypted = l.tls != NULL ||
                                        (c->opt.driver == SQL_MYSQL && c->opt.host[0] == '/'),
                           .max_result_bytes = c->opt.max_result_bytes};
    char *password = c->password;
    usize password_len = c->password_len;
    if (c->opt.driver == SQL_MYSQL && password) {
        // The session wipes what it is given; this copy stays for cancelling.
        password = malloc(password_len + 1);
        ASSERT(password);
        memcpy(password, c->password, password_len + 1);
    } else {
        c->password = NULL;
        c->password_len = 0;
    }
    void *s = c->ops->open(&so, password, password_len);
    free(password); // wiped by open
    if (!linked) {
        c->ops->eof(s, why);
        deliver(c, s);
    } else {
        c->ops->start(s);
        serve(c, &l, s);
        deliver(c, s);
    }
    c->ops->free(s);
    link_close(&l);
    forget_password(c);
    pthread_mutex_lock(&c->mutex);
    c->thread_done = true;
    bool closed = c->closed;
    pthread_mutex_unlock(&c->mutex);
    if (closed) conn_free(c);
    scratch_release();
    pthread_mutex_lock(&g_mutex);
    g_threads--;
    pthread_mutex_unlock(&g_mutex);
    return NULL;
}

// The events of a connection that cannot be made at all (a driver not built in).
static void *refused_thread(void *arg) {
    DbConn *c = arg;
    pthread_mutex_lock(&c->mutex);
    if (!c->closed) {
        PgEvent e = {.kind = PG_EV_FAILED, .arena = arena_new(KB(1))};
        e.text = str_dup(e.arena, S("this driver is not available in this build"));
        array_push(&c->events, e);
        if (c->wake) c->wake(c->user);
    }
    c->thread_done = true;
    bool closed = c->closed;
    pthread_mutex_unlock(&c->mutex);
    if (closed) conn_free(c);
    pthread_mutex_lock(&g_mutex);
    g_threads--;
    pthread_mutex_unlock(&g_mutex);
    return NULL;
}

// --- the main thread's side ------------------------------------------------------------

DbConn *db_open(const DbConnect *o, char *password, void (*wake)(void *user), void *user) {
    DbConn *c = calloc(1, sizeof *c);
    ASSERT(c);
    pthread_mutex_init(&c->mutex, NULL);
    snprintf(c->host, sizeof c->host, "%s", o->host && o->host[0] ? o->host : "localhost");
    snprintf(c->tls_host, sizeof c->tls_host, "%s", o->tls_host ? o->tls_host : "");
    snprintf(c->database, sizeof c->database, "%s", o->database ? o->database : "");
    snprintf(c->user_name, sizeof c->user_name, "%s", o->user ? o->user : "");
    snprintf(c->app, sizeof c->app, "%s", o->application_name ? o->application_name : "Wye");
    snprintf(c->rootcert, sizeof c->rootcert, "%s", o->sslrootcert ? o->sslrootcert : "");
    snprintf(c->program, sizeof c->program, "%s", g_sqlite_program);
    c->opt = *o;
    c->opt.host = c->host;
    c->opt.tls_host = c->tls_host;
    c->opt.database = c->database;
    c->opt.user = c->user_name;
    c->opt.application_name = c->app;
    c->opt.sslrootcert = c->rootcert;
    if (!c->opt.port) c->opt.port = default_port(o->driver);
    c->ops = ops_of(o->driver);
    if (password) {
        c->password_len = strlen(password);
        c->password = malloc(c->password_len + 1);
        ASSERT(c->password);
        memcpy(c->password, password, c->password_len + 1);
        crypto_wipe(password, c->password_len);
    }
    c->wake = wake;
    c->user = user;
    int fds[2];
    ASSERT(pipe(fds) == 0);
    nonblocking(fds[0]);
    nonblocking(fds[1]);
    c->pipe_r = fds[0];
    c->pipe_w = fds[1];
    pthread_mutex_lock(&g_mutex);
    g_threads++;
    pthread_mutex_unlock(&g_mutex);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    bool available = c->ops && c->ops->open;
    ASSERT(pthread_create(&t, &attr, available ? conn_thread : refused_thread, c) == 0);
    pthread_attr_destroy(&attr);
    return c;
}

static u64 queue(DbConn *c, char kind, u64 id, const PgQuery *q) {
    DbReq r = {kind, id, {0}, NULL};
    pthread_mutex_lock(&c->mutex);
    if (kind == 'r') r.id = id = ++c->next_id;
    if (q) {
        // A copy the thread owns; the session copies it again into its own queue.
        r.arena = arena_new(0);
        r.q = *q;
        r.q.sql = str_dup(r.arena, q->sql);
        if (q->param_count) {
            Str *values = arena_alloc_n(r.arena, Str, q->param_count);
            bool *nulls = arena_alloc_n(r.arena, bool, q->param_count);
            for (u32 i = 0; i < q->param_count; i++) {
                nulls[i] = q->nulls ? q->nulls[i] : false;
                values[i] = nulls[i] ? (Str){0} : str_dup(r.arena, q->params[i]);
            }
            r.q.params = values;
            r.q.nulls = nulls;
        }
    }
    array_push(&c->requests, r);
    pthread_mutex_unlock(&c->mutex);
    nudge(c);
    return id;
}

u64 db_run(DbConn *c, const PgQuery *q) {
    return queue(c, 'r', 0, q);
}

void db_fetch(DbConn *c, u64 request) {
    queue(c, 'f', request, NULL);
}

void db_finish(DbConn *c, u64 request) {
    queue(c, 'x', request, NULL);
}

void db_cancel(DbConn *c) {
    queue(c, 'c', 0, NULL);
}

bool db_poll(DbConn *c, PgEvent *out) {
    pthread_mutex_lock(&c->mutex);
    bool got = c->events.len > 0;
    if (got) {
        *out = c->events.items[0];
        array_remove(&c->events, 0);
    }
    pthread_mutex_unlock(&c->mutex);
    return got;
}

bool db_ready(DbConn *c) {
    pthread_mutex_lock(&c->mutex);
    bool ready = c->ready;
    pthread_mutex_unlock(&c->mutex);
    return ready;
}

Str db_parameter(DbConn *c, const char *name, Arena *arena) {
    Str out = S("");
    pthread_mutex_lock(&c->mutex);
    for (u32 i = 0; i < ARRAY_LEN(k_params); i++)
        if (!strcmp(k_params[i], name)) out = str_dup(arena, str_from_cstr(c->params[i]));
    pthread_mutex_unlock(&c->mutex);
    return out;
}

void db_close(DbConn *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mutex);
    c->closed = true;
    bool done = c->thread_done;
    // The thread frees the connection once it sees `closed`, so it is woken while the lock
    // still keeps it from looking.
    if (!done) nudge(c);
    pthread_mutex_unlock(&c->mutex);
    if (done) conn_free(c);
}

bool db_wait_all(u32 timeout_ms) {
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    pthread_mutex_lock(&g_mutex);
    while (g_threads > 0) {
        u64 now = os_now_ns();
        if (now >= deadline) break;
        pthread_mutex_unlock(&g_mutex);
        os_sleep_ms((u32)MIN((deadline - now) / 1000000 + 1, 10));
        pthread_mutex_lock(&g_mutex);
    }
    bool all = g_threads == 0;
    pthread_mutex_unlock(&g_mutex);
    return all;
}
