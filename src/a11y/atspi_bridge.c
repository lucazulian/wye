#include "a11y/atspi_bridge.h"

#include "a11y/atspi.h"
#include "a11y/dbus.h"
#include "platform/socket.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// How long the bus is given to take or to answer something before the bridge gives up.
#define IO_TIMEOUT_MS 5000
// Signals not yet sent beyond this are dropped: a bus that does not read must not make the
// window's thread keep every change for it.
#define PENDING_MAX (4u << 20)

#define BUS_NAME "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define A11Y_BUS_NAME "org.a11y.Bus"
#define A11Y_BUS_PATH "/org/a11y/bus"
#define PROPERTIES "org.freedesktop.DBus.Properties"

typedef struct Conn {
    int fd;
    ByteBuf in;
    // The reply a call is waiting for, copied out of `in`.
    u32 awaited;
    bool answered;
    ByteBuf reply;
} Conn;

struct AtspiBridge {
    AtspiBridgeConfig config;
    char address[512];
    pthread_t thread;
    pthread_mutex_t lock;
    // Under the lock: the trees, the messages waiting to be sent, the scratch arena.
    AtspiApp app;
    ByteBuf pending;
    Arena *arena;
    int wake[2];
    atomic_int state;
    atomic_bool screen_reader;
    atomic_bool stop;
    Conn session, a11y;
    u32 session_serial;
};

// --- bytes in and out ---

static bool wait_fd(int fd, short events) {
    struct pollfd p = {.fd = fd, .events = events};
    for (;;) {
        int n = poll(&p, 1, IO_TIMEOUT_MS);
        if (n > 0) return true;
        if (n == 0 || errno != EINTR) return false;
    }
}

static bool send_all(int fd, const u8 *data, usize len) {
    while (len) {
        ssize_t n = write(fd, data, len);
        if (n > 0) {
            data += n;
            len -= (usize)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!wait_fd(fd, POLLOUT)) return false;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

// Appends what the socket has; false when it hung up or failed.
static bool read_some(Conn *c) {
    u8 buf[16384];
    for (;;) {
        ssize_t n = read(c->fd, buf, sizeof buf);
        if (n > 0) {
            array_append(&c->in, buf, (usize)n);
            return true;
        }
        if (n < 0 && errno == EINTR) continue;
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }
}

static void conn_close(Conn *c) {
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    array_free(&c->in);
    array_free(&c->reply);
}

// The SASL exchange that opens a connection: who we are is what the socket says (EXTERNAL),
// named by the user id in hexadecimal digits of its decimal ones.
static bool authenticate(Conn *c) {
    char uid[32], line[128];
    snprintf(uid, sizeof uid, "%lu", (unsigned long)getuid());
    usize n = (usize)snprintf(line, sizeof line, "%cAUTH EXTERNAL ", 0);
    for (const char *p = uid; *p; p++) n += (usize)snprintf(line + n, sizeof line - n, "%02x", *p);
    n += (usize)snprintf(line + n, sizeof line - n, "\r\n");
    if (!send_all(c->fd, (const u8 *)line, n)) return false;
    for (;;) {
        Str got = {(const char *)c->in.items, c->in.len};
        usize end = str_find(got, S("\r\n"));
        if (end != STR_NPOS) {
            if (!str_starts_with(got, S("OK"))) return false;
            usize rest = c->in.len - (end + 2);
            memmove(c->in.items, c->in.items + end + 2, rest);
            c->in.len = rest;
            break;
        }
        if (c->in.len > 4096 || !wait_fd(c->fd, POLLIN) || !read_some(c)) return false;
    }
    return send_all(c->fd, (const u8 *)"BEGIN\r\n", 7);
}

static bool conn_open(Conn *c, Str address) {
    char path[256];
    c->fd = -1;
    if (!dbus_address_path(address, path, sizeof path)) return false;
    c->fd = socket_connect_unix(path);
    return c->fd >= 0 && authenticate(c);
}

// --- messages ---

static void on_a11y(AtspiBridge *b, const DbusMsg *m) {
    if (m->type != DBUS_CALL) return;
    ByteBuf out = {0};
    AtspiRequest request;
    pthread_mutex_lock(&b->lock);
    atspi_call(&b->app, m, &out, &request, b->arena);
    if (request.window && b->config.request) b->config.request(request.window, &request.req);
    arena_clear(b->arena);
    pthread_mutex_unlock(&b->lock);
    if (out.len && !send_all(b->a11y.fd, out.items, out.len)) atomic_store(&b->stop, true);
    array_free(&out);
}

// org.a11y.Status changed: "sa{sv}as", the interface, what changed, what to ask again.
static void on_session(AtspiBridge *b, const DbusMsg *m) {
    if (m->type != DBUS_SIGNAL || !str_eq(m->member, S("PropertiesChanged")) ||
        !str_eq(m->path, S(A11Y_BUS_PATH)) || !str_starts_with(m->signature, S("sa{sv}")))
        return;
    DbusReader r = dbus_reader(m);
    dbus_get_str(&r);
    u32 len = dbus_get_u32(&r);
    dbus_get_pad(&r, 8);
    usize end = r.pos + len;
    while (!r.bad && r.pos < end) {
        dbus_get_pad(&r, 8);
        Str key = dbus_get_str(&r), sig = dbus_get_sig(&r);
        if (str_eq(key, S("ScreenReaderEnabled")) && str_eq(sig, S("b"))) {
            bool on = dbus_get_bool(&r);
            if (r.bad) return;
            atomic_store(&b->screen_reader, on);
            if (b->config.changed) b->config.changed();
        } else {
            dbus_skip(&r, sig);
        }
    }
}

// Takes the whole messages out of what was read. False when the bytes are not D-Bus.
static bool dispatch(AtspiBridge *b, Conn *c) {
    usize at = 0;
    bool ok = true;
    if (!c->in.len) return true;
    while (ok && !atomic_load(&b->stop)) {
        DbusMsg m;
        usize used;
        int got = dbus_decode((Str){(const char *)c->in.items + at, c->in.len - at}, &m, &used);
        if (got < 0) ok = false;
        if (got <= 0) break;
        if (c->awaited && m.reply_serial == c->awaited &&
            (m.type == DBUS_RETURN || m.type == DBUS_ERROR)) {
            array_clear(&c->reply);
            array_append(&c->reply, c->in.items + at, used);
            c->awaited = 0;
            c->answered = true;
        } else if (c == &b->a11y) {
            on_a11y(b, &m);
        } else {
            on_session(b, &m);
        }
        at += used;
    }
    memmove(c->in.items, c->in.items + at, c->in.len - at);
    c->in.len -= at;
    return ok;
}

static bool send_msg(Conn *c, const DbusMsg *m) {
    ByteBuf out = {0};
    dbus_encode(&out, m);
    bool ok = send_all(c->fd, out.items, out.len);
    array_free(&out);
    return ok;
}

// Sends a call and waits for its answer, answering what arrives meanwhile. False when the
// answer is an error or does not come; *reply points into the connection until its next call.
static bool call(AtspiBridge *b, Conn *c, DbusMsg *m, DbusMsg *reply) {
    m->type = DBUS_CALL;
    c->awaited = m->serial;
    c->answered = false;
    if (!send_msg(c, m)) return false;
    while (!c->answered) {
        if (atomic_load(&b->stop) || !dispatch(b, c)) return false;
        if (c->answered) break;
        if (!wait_fd(c->fd, POLLIN) || !read_some(c)) return false;
    }
    usize used;
    return dbus_decode((Str){(const char *)c->reply.items, c->reply.len}, reply, &used) == 1 &&
           reply->type == DBUS_RETURN;
}

static u32 next_serial(AtspiBridge *b, Conn *c) {
    if (c == &b->session) return ++b->session_serial;
    pthread_mutex_lock(&b->lock);
    u32 serial = ++b->app.serial;
    pthread_mutex_unlock(&b->lock);
    return serial;
}

static bool hello(AtspiBridge *b, Conn *c, char *name, usize cap) {
    DbusMsg reply, m = {.serial = next_serial(b, c),
                        .destination = S(BUS_NAME),
                        .path = S(BUS_PATH),
                        .interface = S(BUS_NAME),
                        .member = S("Hello")};
    if (!call(b, c, &m, &reply)) return false;
    DbusReader r = dbus_reader(&reply);
    Str unique = dbus_get_str(&r);
    if (r.bad || !unique.len || unique.len >= cap) return false;
    memcpy(name, unique.ptr, unique.len);
    name[unique.len] = 0;
    return true;
}

// The session bus: whether a screen reader is on, and where the accessibility bus is.
static bool ask_session(AtspiBridge *b, ByteBuf *a11y_address) {
    Conn *c = &b->session;
    char name[64];
    if (!conn_open(c, str_from_cstr(b->address)) || !hello(b, c, name, sizeof name)) return false;

    ByteBuf body = {0};
    dbus_put_str(&body, S("type='signal',interface='" PROPERTIES "',member='PropertiesChanged',"
                          "path='" A11Y_BUS_PATH "'"));
    DbusMsg reply, match = {.serial = next_serial(b, c),
                            .destination = S(BUS_NAME),
                            .path = S(BUS_PATH),
                            .interface = S(BUS_NAME),
                            .member = S("AddMatch"),
                            .signature = S("s"),
                            .body = {(const char *)body.items, body.len}};
    bool ok = call(b, c, &match, &reply);
    array_clear(&body);

    dbus_put_str(&body, S("org.a11y.Status"));
    dbus_put_str(&body, S("ScreenReaderEnabled"));
    DbusMsg get = {.serial = next_serial(b, c),
                   .destination = S(A11Y_BUS_NAME),
                   .path = S(A11Y_BUS_PATH),
                   .interface = S(PROPERTIES),
                   .member = S("Get"),
                   .signature = S("ss"),
                   .body = {(const char *)body.items, body.len}};
    // A session without the status is one where no screen reader is on.
    if (ok && call(b, c, &get, &reply)) {
        DbusReader r = dbus_reader(&reply);
        Str sig = dbus_get_sig(&r);
        bool on = dbus_get_bool(&r);
        if (!r.bad && str_eq(sig, S("b"))) atomic_store(&b->screen_reader, on);
    }
    array_free(&body);
    if (!ok) return false;

    DbusMsg where = {.serial = next_serial(b, c),
                     .destination = S(A11Y_BUS_NAME),
                     .path = S(A11Y_BUS_PATH),
                     .interface = S(A11Y_BUS_NAME),
                     .member = S("GetAddress")};
    if (!call(b, c, &where, &reply)) return false;
    DbusReader r = dbus_reader(&reply);
    Str address = dbus_get_str(&r);
    if (r.bad) return false;
    array_append(a11y_address, address.ptr, address.len);
    return true;
}

// The accessibility bus: a name there, and the application put under the desktop.
static bool register_app(AtspiBridge *b, Str address) {
    Conn *c = &b->a11y;
    char name[64];
    if (!conn_open(c, address) || !hello(b, c, name, sizeof name)) return false;
    pthread_mutex_lock(&b->lock);
    snprintf(b->app.name, sizeof b->app.name, "%s", name);
    pthread_mutex_unlock(&b->lock);

    ByteBuf body = {0};
    dbus_pad(&body, 8);
    dbus_put_str(&body, str_from_cstr(name));
    dbus_put_str(&body, S(ATSPI_ROOT));
    DbusMsg reply, embed = {.serial = next_serial(b, c),
                            .destination = S("org.a11y.atspi.Registry"),
                            .path = S(ATSPI_ROOT),
                            .interface = S("org.a11y.atspi.Socket"),
                            .member = S("Embed"),
                            .signature = S("(so)"),
                            .body = {(const char *)body.items, body.len}};
    bool ok = call(b, c, &embed, &reply);
    array_free(&body);
    if (!ok) return false;
    DbusReader r = dbus_reader(&reply);
    dbus_get_pad(&r, 8);
    Str parent = dbus_get_str(&r), path = dbus_get_str(&r);
    if (r.bad || parent.len >= sizeof b->app.parent_name || path.len >= sizeof b->app.parent_path)
        return false;
    pthread_mutex_lock(&b->lock);
    memcpy(b->app.parent_name, parent.ptr, parent.len);
    b->app.parent_name[parent.len] = 0;
    memcpy(b->app.parent_path, path.ptr, path.len);
    b->app.parent_path[path.len] = 0;
    // The windows published while the bus was being found.
    for (u32 slot = 0; slot < ATSPI_WINDOWS; slot++)
        if (b->app.windows[slot].key)
            atspi_window_event(&b->app, slot, true, &b->pending, b->arena);
    arena_clear(b->arena);
    atomic_store(&b->state, ATSPI_BRIDGE_REGISTERED);
    pthread_mutex_unlock(&b->lock);
    return true;
}

static bool flush(AtspiBridge *b) {
    pthread_mutex_lock(&b->lock);
    ByteBuf out = b->pending;
    b->pending = (ByteBuf){0};
    pthread_mutex_unlock(&b->lock);
    bool ok = !out.len || send_all(b->a11y.fd, out.items, out.len);
    array_free(&out);
    return ok;
}

static void *run(void *arg) {
    AtspiBridge *b = arg;
    ByteBuf address = {0};
    bool ok = ask_session(b, &address);
    // The answer about the screen reader is in: a window waiting to know may draw.
    if (b->config.changed) b->config.changed();
    ok = ok && register_app(b, (Str){(const char *)address.items, address.len});
    array_free(&address);
    while (ok && !atomic_load(&b->stop)) {
        if (!flush(b) || !dispatch(b, &b->a11y)) break;
        struct pollfd fds[3] = {{.fd = b->wake[0], .events = POLLIN},
                                {.fd = b->a11y.fd, .events = POLLIN},
                                {.fd = b->session.fd, .events = POLLIN}};
        if (poll(fds, 3, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[0].revents) {
            u8 drain[64];
            if (read(b->wake[0], drain, sizeof drain) < 0 && errno != EAGAIN && errno != EINTR)
                break;
        }
        if (fds[1].revents && !read_some(&b->a11y)) break;
        if (fds[2].revents) {
            // The session going away is no reason to stop answering.
            if (!read_some(&b->session) || !dispatch(b, &b->session)) {
                close(b->session.fd);
                b->session.fd = -1;
            }
        }
    }
    atomic_store(&b->state, ATSPI_BRIDGE_FAILED);
    return NULL;
}

// --- the window's side ---

AtspiBridge *atspi_bridge_start(const AtspiBridgeConfig *config) {
    AtspiBridge *b = calloc(1, sizeof *b);
    ASSERT(b);
    b->config = *config;
    snprintf(b->address, sizeof b->address, "%.*s", STR_ARG(config->address));
    b->config.address = (Str){0};
    b->arena = arena_new(0);
    b->session.fd = b->a11y.fd = -1;
    atomic_init(&b->state, ATSPI_BRIDGE_CONNECTING);
    pthread_mutex_init(&b->lock, NULL);
    b->wake[0] = b->wake[1] = -1;
    if (pipe(b->wake) != 0 || pthread_create(&b->thread, NULL, run, b) != 0) {
        atomic_store(&b->state, ATSPI_BRIDGE_FAILED);
        atomic_store(&b->stop, true);
    }
    return b;
}

static void wake(AtspiBridge *b) {
    u8 one = 1;
    if (b->wake[1] >= 0 && write(b->wake[1], &one, 1) < 0) return; // full: it will wake anyway
}

void atspi_bridge_stop(AtspiBridge *b) {
    if (!b) return;
    bool started = !atomic_exchange(&b->stop, true);
    if (started) {
        wake(b);
        // A thread still waiting for the bus to answer gives up within IO_TIMEOUT_MS.
        pthread_join(b->thread, NULL);
    }
    conn_close(&b->session);
    conn_close(&b->a11y);
    if (b->wake[0] >= 0) close(b->wake[0]);
    if (b->wake[1] >= 0) close(b->wake[1]);
    atspi_free(&b->app);
    array_free(&b->pending);
    arena_free(b->arena);
    pthread_mutex_destroy(&b->lock);
    free(b);
}

AtspiBridgeState atspi_bridge_state(const AtspiBridge *b) {
    return (AtspiBridgeState)atomic_load(&b->state);
}

bool atspi_bridge_screen_reader(const AtspiBridge *b) {
    return atomic_load(&b->screen_reader);
}

// Made again from nothing each time, so that what the copy holds does not grow with every
// change a window ever had.
static void copy_tree(A11yTree *copy, const A11yTree *tree) {
    static const A11yTree k_empty = {0};
    A11yEvents all = {0};
    a11y_tree_clear(copy);
    a11y_diff(&k_empty, tree, &all);
    a11y_apply(copy, all.items, (u32)all.len);
    array_free(&all);
}

void atspi_bridge_publish(AtspiBridge *b, void *window, const A11yTree *tree, bool changed, i32 x,
                          i32 y) {
    pthread_mutex_lock(&b->lock);
    bool registered = atomic_load(&b->state) == ATSPI_BRIDGE_REGISTERED;
    bool room = b->pending.len < PENDING_MAX;
    i32 slot = atspi_window(&b->app, window, tree != NULL);
    if (slot >= 0 && !tree) {
        if (registered) atspi_window_event(&b->app, (u32)slot, false, &b->pending, b->arena);
        atspi_window_remove(&b->app, (u32)slot);
    } else if (slot >= 0) {
        AtspiWindow *w = &b->app.windows[slot];
        bool fresh = !w->tree->nodes.len;
        w->x = x;
        w->y = y;
        if (changed || fresh) {
            // Compared with the copy rather than trusting the caller's events: the copy is
            // then right whatever was published before it existed.
            if (registered && room && !fresh) {
                A11yEvents ev = {0};
                a11y_diff(w->tree, tree, &ev);
                atspi_events(&b->app, (u32)slot, w->tree, tree, ev.items, (u32)ev.len, &b->pending,
                             b->arena);
                array_free(&ev);
            }
            copy_tree(w->tree, tree);
            if (registered && fresh)
                atspi_window_event(&b->app, (u32)slot, true, &b->pending, b->arena);
        }
    }
    arena_clear(b->arena);
    bool send = b->pending.len > 0;
    pthread_mutex_unlock(&b->lock);
    if (send) wake(b);
}

void atspi_bridge_announce(AtspiBridge *b, void *window, Str text) {
    pthread_mutex_lock(&b->lock);
    i32 slot = atspi_window(&b->app, window, false);
    if (slot >= 0 && atomic_load(&b->state) == ATSPI_BRIDGE_REGISTERED &&
        b->pending.len < PENDING_MAX)
        atspi_announce(&b->app, (u32)slot, text, &b->pending, b->arena);
    arena_clear(b->arena);
    bool send = b->pending.len > 0;
    pthread_mutex_unlock(&b->lock);
    if (send) wake(b);
}
