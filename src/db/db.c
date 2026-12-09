#include "db/db.h"

#include "base/array.h"
#include "base/secret.h"
#include "platform/os.h"
#include "platform/socket.h"
#include "platform/tls.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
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
    char host[256], tls_host[256], database[128], user_name[128], app[64], rootcert[1024];
    DbConnect opt;
    char *password;
    usize password_len;
};

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static u32 g_threads;

bool db_ssl_mode_parse(Str text, DbSslMode *out) {
    static const char *const names[] = {"disable", "allow",     "prefer",
                                        "require", "verify-ca", "verify-full"};
    for (u32 i = 0; i < ARRAY_LEN(names); i++) {
        if (str_eq(text, str_from_cstr(names[i]))) {
            *out = (DbSslMode)i;
            return true;
        }
    }
    return false;
}

const char *db_ssl_mode_name(DbSslMode mode) {
    static const char *const names[] = {"disable", "allow",     "prefer",
                                        "require", "verify-ca", "verify-full"};
    return (u32)mode < ARRAY_LEN(names) ? names[mode] : "?";
}

// --- the thread's input and output -------------------------------------------------------

static void free_req(DbReq *r) {
    if (r->arena) arena_free(r->arena);
    r->arena = NULL;
}

static void conn_free(DbConn *c) {
    for (usize i = 0; i < c->requests.len; i++) free_req(&c->requests.items[i]);
    array_free(&c->requests);
    for (usize i = 0; i < c->events.len; i++) pg_event_free(&c->events.items[i]);
    array_free(&c->events);
    if (c->password) {
        crypto_wipe(c->password, c->password_len);
        free(c->password);
    }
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
static void deliver(DbConn *c, PgConn *pg) {
    PgEvent e;
    bool any = false;
    pthread_mutex_lock(&c->mutex);
    while (pg_conn_next_event(pg, &e)) {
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
        Str v = pg_conn_parameter(pg, k_params[i]);
        snprintf(c->params[i], sizeof c->params[i], "%.*s", (int)MIN(v.len, 127), v.ptr);
    }
    // Called with the mutex held, so db_close cannot return between the check and the call.
    if (any && !c->closed && c->wake) c->wake(c->user);
    pthread_mutex_unlock(&c->mutex);
}

// --- connecting ------------------------------------------------------------------------

typedef struct Link {
    int fd;
    Tls *tls;
} Link;

static void link_close(Link *l) {
    if (l->tls) tls_free(l->tls);
    if (l->fd >= 0) close(l->fd);
    l->tls = NULL;
    l->fd = -1;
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
        // A local server's socket file, as libpq names it.
        char path[1100];
        snprintf(path, sizeof path, "%s/.s.PGSQL.%u", o->host, (unsigned)o->port);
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

// SSLRequest, then TLS if the server agrees. False with a reason when sslmode cannot be met.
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
    TlsClientOptions to = {0};
    bool rootcert = o->sslrootcert && o->sslrootcert[0];
    // libpq: "require" with a root certificate file behaves as "verify-ca".
    to.verify = o->sslmode == DB_SSL_VERIFY_FULL             ? TLS_VERIFY_FULL
                : o->sslmode == DB_SSL_VERIFY_CA             ? TLS_VERIFY_CA
                : (o->sslmode == DB_SSL_REQUIRE && rootcert) ? TLS_VERIFY_CA
                                                             : TLS_VERIFY_NONE;
    to.host = o->tls_host && o->tls_host[0] ? o->tls_host : o->host;
    to.root_cert = rootcert ? o->sslrootcert : NULL;
    char err[256];
    l->tls = tls_client(l->fd, &to, err, sizeof err);
    if (!l->tls) {
        snprintf(why, cap, "TLS: %s", err);
        return false;
    }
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

static bool link_open(DbConn *c, Link *l, u32 timeout_ms, char *why, usize cap) {
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    l->fd = open_fd(c, deadline, why, cap);
    l->tls = NULL;
    if (l->fd < 0) return false;
    if (!negotiate(c, l, deadline, why, cap)) {
        link_close(l);
        return false;
    }
    return true;
}

// --- the session's input and output ----------------------------------------------------

// Writes what it can without waiting. False when the connection broke.
static bool link_write(Link *l, PgConn *pg, bool *want_out) {
    *want_out = false;
    for (;;) {
        Str out = pg_conn_out(pg);
        if (!out.len) return true;
        if (l->tls) {
            usize sent = 0;
            TlsStatus st = tls_write(l->tls, out.ptr, out.len, &sent);
            if (st == TLS_OK) {
                pg_conn_sent(pg, sent);
                continue;
            }
            if (st == TLS_WANT_WRITE || st == TLS_WANT_READ) {
                *want_out = st == TLS_WANT_WRITE;
                return true;
            }
            return false;
        }
        ssize_t n = send(l->fd, out.ptr, out.len, 0);
        if (n > 0) {
            pg_conn_sent(pg, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            *want_out = true;
            return true;
        }
        return false;
    }
}

// Reads what is there. False at the end of the stream (why says how it ended).
static bool link_read(Link *l, PgConn *pg, bool *want_out, char *why, usize cap) {
    u8 buf[KB(64)];
    for (;;) {
        if (pg_conn_state(pg) == PG_FAILED || pg_conn_state(pg) == PG_CLOSED) return true;
        if (l->tls) {
            usize got = 0;
            TlsStatus st = tls_read(l->tls, buf, sizeof buf, &got);
            if (st == TLS_OK) {
                pg_conn_feed(pg, buf, got);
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
        ssize_t n = recv(l->fd, buf, sizeof buf, 0);
        if (n > 0) {
            pg_conn_feed(pg, buf, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return true;
        snprintf(why, cap, "%s", n == 0 ? "the server closed the connection" : strerror(errno));
        return false;
    }
}

// A CancelRequest on a connection of its own; the server closes it when done.
static void send_cancel(DbConn *c, PgConn *pg, bool tls) {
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

// --- the thread ------------------------------------------------------------------------

static void take_requests(DbConn *c, PgConn *pg, bool tls, bool *closed) {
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
                pg_conn_run(pg, r->id, &r->q);
                break;
            case 'f':
                pg_conn_fetch(pg, r->id);
                break;
            case 'x':
                pg_conn_finish(pg, r->id);
                break;
            case 'c':
                if (pg_conn_state(pg) == PG_BUSY) send_cancel(c, pg, tls);
                break;
            default:
                break;
            }
        }
        free_req(r);
    }
    array_free(&mine);
}

static void *conn_thread(void *arg) {
    DbConn *c = arg;
    char why[400] = "";
    Link l = {-1, NULL};
    u32 timeout = c->opt.connect_timeout_ms ? c->opt.connect_timeout_ms : 10000;
    bool linked = link_open(c, &l, timeout, why, sizeof why);
    PgOptions po = {.user = c->opt.user,
                    .database = c->opt.database,
                    .application_name = c->opt.application_name,
                    .read_only = c->opt.read_only,
                    .encrypted = l.tls != NULL,
                    .max_result_bytes = c->opt.max_result_bytes};
    PgConn *pg = pg_conn_new(&po, c->password, c->password_len);
    free(c->password); // wiped by pg_conn_new
    c->password = NULL;
    c->password_len = 0;
    if (!linked) {
        pg_conn_eof(pg, why);
        deliver(c, pg);
    } else {
        pg_conn_start(pg);
        bool want_out = false;
        for (;;) {
            bool closed;
            take_requests(c, pg, l.tls != NULL, &closed);
            if (closed) {
                // Politely, but without waiting long for a server that does not read.
                pg_conn_terminate(pg);
                u64 deadline = os_now_ns() + 200000000ull;
                while (pg_conn_out(pg).len && os_now_ns() < deadline) {
                    if (!link_write(&l, pg, &want_out)) break;
                    if (want_out) wait_fd(c, l.fd, POLLOUT, deadline, false);
                }
                break;
            }
            if (!link_write(&l, pg, &want_out)) pg_conn_eof(pg, "the connection broke");
            deliver(c, pg);
            PgState st = pg_conn_state(pg);
            if (st == PG_FAILED || st == PG_CLOSED) break;
            int ms = -1;
            u64 deadline = pg_conn_deadline(pg);
            if (deadline) {
                u64 now = os_now_ns();
                ms = deadline > now ? (int)MIN((deadline - now) / 1000000 + 1, 60000) : 0;
            }
            if (l.tls && tls_pending(l.tls)) ms = 0;
            struct pollfd p[2] = {{l.fd, (short)(POLLIN | (want_out ? POLLOUT : 0)), 0},
                                  {c->pipe_r, POLLIN, 0}};
            int n = poll(p, 2, ms);
            if (n < 0 && errno != EINTR) {
                pg_conn_eof(pg, strerror(errno));
            } else {
                if (p[1].revents & POLLIN) drain(c->pipe_r);
                if (n == 0 || (p[0].revents) || (l.tls && tls_pending(l.tls))) {
                    char lost[300] = "";
                    if (!link_read(&l, pg, &want_out, lost, sizeof lost)) pg_conn_eof(pg, lost);
                }
            }
            pg_conn_tick(pg, os_now_ns());
        }
        deliver(c, pg);
    }
    pg_conn_free(pg);
    link_close(&l);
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
    c->opt = *o;
    c->opt.host = c->host;
    c->opt.tls_host = c->tls_host;
    c->opt.database = c->database;
    c->opt.user = c->user_name;
    c->opt.application_name = c->app;
    c->opt.sslrootcert = c->rootcert;
    if (!c->opt.port) c->opt.port = 5432;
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
    for (int i = 0; i < 2; i++) {
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
    }
    c->pipe_r = fds[0];
    c->pipe_w = fds[1];
    pthread_mutex_lock(&g_mutex);
    g_threads++;
    pthread_mutex_unlock(&g_mutex);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    ASSERT(pthread_create(&t, &attr, conn_thread, c) == 0);
    pthread_attr_destroy(&attr);
    return c;
}

static u64 queue(DbConn *c, char kind, u64 id, const PgQuery *q) {
    DbReq r = {kind, id, {0}, NULL};
    pthread_mutex_lock(&c->mutex);
    if (kind == 'r') r.id = id = ++c->next_id;
    if (q) {
        // A copy the thread owns; pg_conn_run copies it again into its own queue.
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
