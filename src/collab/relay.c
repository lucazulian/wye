#include "collab/relay.h"

#include "base/array.h"
#include "collab/crypto.h"
#include "collab/net.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#define HANDSHAKE_NS 10000000000ull // to say hello and answer the challenge
#define STALL_NS 30000000000ull     // a full queue that does not move
// An adopted connection's hello comes after ssh has logged in and started wye-host.
#define ADOPTED_HANDSHAKE_NS 60000000000ull

typedef struct Room Room;

typedef enum ConnStep { CONN_HELLO, CONN_AUTH, CONN_OPEN } ConnStep;

typedef struct Conn {
    int fd;
    ConnStep step;
    RelayMsg hello;
    u8 nonce[32];
    Room *room;
    u32 id; // of a guest in its room
    ByteBuf in, out;
    usize out_pos;
    u64 since_ns, heard_ns, moved_ns;
    bool closing; // flush, then hang up
    bool dead;
    bool adopted; // relay_adopt: a transport's pipe, not a TCP connection
} Conn;

struct Room {
    u8 id[NET_ROOM_LEN], claim[32];
    Conn *host;
    Array(Conn *) guests;
    u32 next_id;
    u64 empty_since_ns;
};

struct Relay {
    int listen_fd;
    RelayConfig cfg;
    Array(Conn *) conns;
    Array(Room *) rooms;
    Array(struct pollfd) polls;
    int wake_r, wake_w;
    pthread_t thread;
    bool threaded;
    atomic_bool stop, drop;
    atomic_uint room_count, conn_count;
};

Relay *relay_new(int listen_fd, const RelayConfig *config) {
    Relay *r = calloc(1, sizeof *r);
    ASSERT(r);
    r->listen_fd = listen_fd;
    if (config) r->cfg = *config;
    r->cfg.password = strdup(r->cfg.password ? r->cfg.password : "");
    if (!r->cfg.max_rooms) r->cfg.max_rooms = 256;
    if (!r->cfg.max_guests) r->cfg.max_guests = 32;
    if (!r->cfg.max_connections) r->cfg.max_connections = 1024;
    if (!r->cfg.room_idle_ms) r->cfg.room_idle_ms = 600000;
    if (!r->cfg.silence_ms) r->cfg.silence_ms = 60000;
    if (!r->cfg.queue_bytes) r->cfg.queue_bytes = MB(4);
    int p[2];
    ASSERT(pipe(p) == 0);
    r->wake_r = p[0];
    r->wake_w = p[1];
    for (int i = 0; i < 2; i++) {
        fcntl(p[i], F_SETFD, FD_CLOEXEC);
        fcntl(p[i], F_SETFL, fcntl(p[i], F_GETFL) | O_NONBLOCK);
    }
    return r;
}

static void conn_put(Conn *c, const RelayMsg *m) {
    if (c->dead || c->closing) return;
    if (c->out_pos == c->out.len) {
        array_clear(&c->out);
        c->out_pos = 0;
        c->moved_ns = os_now_ns();
    }
    relay_encode(m, &c->out);
}

static usize conn_queued(const Conn *c) {
    return c->out.len - c->out_pos;
}

static void conn_kill(Relay *r, Conn *c);

static void room_remove_guest(Room *room, Conn *c) {
    for (usize i = 0; i < room->guests.len; i++) {
        if (room->guests.items[i] != c) continue;
        array_remove(&room->guests, i);
        break;
    }
}

// Marks a connection as gone and tells those it concerns.
static void conn_kill(Relay *r, Conn *c) {
    if (c->dead) return;
    c->dead = true;
    Room *room = c->room;
    c->room = NULL;
    if (!room) return;
    if (room->host == c) {
        // Without the host there is nobody to talk to: guests come back later.
        room->host = NULL;
        room->empty_since_ns = os_now_ns();
        while (room->guests.len) {
            Conn *g = array_pop(&room->guests);
            g->room = NULL;
            conn_kill(r, g);
        }
    } else {
        room_remove_guest(room, c);
        if (room->host) conn_put(room->host, &(RelayMsg){.type = RL_LEFT, .conn = c->id});
    }
}

static void conn_refuse(Conn *c, RelayError error) {
    conn_put(c, &(RelayMsg){.type = RL_ERROR, .error = error});
    c->closing = true;
}

static Room *room_find(Relay *r, const u8 id[NET_ROOM_LEN]) {
    for (usize i = 0; i < r->rooms.len; i++)
        if (memcmp(r->rooms.items[i]->id, id, NET_ROOM_LEN) == 0) return r->rooms.items[i];
    return NULL;
}

static void conn_enter(Relay *r, Conn *c) {
    Room *room = room_find(r, c->hello.room);
    if (c->hello.role == ROLE_HOST) {
        if (room && (room->host || !crypto_equal(room->claim, c->hello.bytes, 32))) {
            conn_refuse(c, RELAY_ROOM_TAKEN);
            return;
        }
        if (!room) {
            if (r->rooms.len >= r->cfg.max_rooms) {
                conn_refuse(c, RELAY_FULL);
                return;
            }
            room = calloc(1, sizeof *room);
            ASSERT(room);
            memcpy(room->id, c->hello.room, NET_ROOM_LEN);
            memcpy(room->claim, c->hello.bytes, 32);
            array_push(&r->rooms, room);
        }
        room->host = c;
    } else {
        if (!room || !room->host) {
            conn_refuse(c, RELAY_NO_ROOM);
            return;
        }
        if (room->guests.len >= r->cfg.max_guests) {
            conn_refuse(c, RELAY_FULL);
            return;
        }
        c->id = ++room->next_id;
        array_push(&room->guests, c);
        conn_put(room->host, &(RelayMsg){.type = RL_JOINED, .conn = c->id});
    }
    c->room = room;
    c->step = CONN_OPEN;
    conn_put(c, &(RelayMsg){.type = RL_READY, .conn = c->id});
}

static Conn *room_guest(Room *room, u32 id) {
    for (usize i = 0; i < room->guests.len; i++)
        if (room->guests.items[i]->id == id) return room->guests.items[i];
    return NULL;
}

// False for something a well-behaved client never sends.
static bool conn_message(Relay *r, Conn *c, const RelayMsg *m) {
    if (m->type == RL_PING) {
        conn_put(c, &(RelayMsg){.type = RL_PONG});
        return true;
    }
    if (m->type == RL_PONG) return true;
    switch (c->step) {
    case CONN_HELLO:
        if (m->type != RL_HELLO) return false;
        c->hello = *m;
        os_random(c->nonce, 32);
        RelayMsg challenge = {.type = RL_CHALLENGE};
        memcpy(challenge.bytes, c->nonce, 32);
        conn_put(c, &challenge);
        c->step = CONN_AUTH;
        return true;
    case CONN_AUTH: {
        if (m->type != RL_AUTH) return false;
        u8 mac[32];
        relay_auth_mac(mac, str_from_cstr(r->cfg.password), c->nonce, &c->hello);
        if (!crypto_equal(mac, m->bytes, 32))
            conn_refuse(c, RELAY_BAD_PASSWORD);
        else
            conn_enter(r, c);
        return true;
    }
    case CONN_OPEN:
        if (!c->room) return false;
        if (c->room->host == c) {
            Conn *g =
                m->type == RL_HOST_DATA || m->type == RL_KICK ? room_guest(c->room, m->conn) : NULL;
            if (m->type == RL_HOST_DATA) {
                // For a guest that has just left: the host will hear of it.
                if (g) conn_put(g, &(RelayMsg){.type = RL_DATA, .data = m->data, .len = m->len});
                return true;
            }
            if (m->type == RL_KICK) {
                if (g) conn_kill(r, g);
                return true;
            }
            return false;
        }
        if (m->type != RL_DATA) return false;
        // Sent on with the guest's number before it: what would no longer fit in a frame is
        // refused here, where it is a guest's mistake, not found later by an assertion.
        if (m->len > NET_MAX_FRAME - 5) return false;
        conn_put(c->room->host,
                 &(RelayMsg){.type = RL_HOST_DATA, .conn = c->id, .data = m->data, .len = m->len});
        return true;
    }
    return false;
}

static void conn_read(Relay *r, Conn *c) {
    u8 buf[32768];
    ssize_t n = read(c->fd, buf, sizeof buf);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        conn_kill(r, c);
        return;
    }
    if (n < 0) return;
    c->heard_ns = os_now_ns();
    array_append(&c->in, buf, (usize)n);
    usize pos = 0;
    while (!c->dead && !c->closing) {
        RelayMsg m;
        usize used = 0;
        int got = relay_decode(c->in.items + pos, c->in.len - pos, &m, &used);
        if (got == 0) break;
        if (got < 0 || !conn_message(r, c, &m)) {
            conn_refuse(c, RELAY_PROTOCOL);
            break;
        }
        pos += used;
    }
    if (pos) {
        memmove(c->in.items, c->in.items + pos, c->in.len - pos);
        c->in.len -= pos;
    }
}

static void conn_write(Relay *r, Conn *c) {
    while (c->out_pos < c->out.len) {
        ssize_t n = write(c->fd, c->out.items + c->out_pos, c->out.len - c->out_pos);
        if (n > 0) {
            c->out_pos += (usize)n;
            c->moved_ns = os_now_ns();
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            break;
        } else {
            conn_kill(r, c);
            return;
        }
    }
    if (c->out_pos == c->out.len) {
        array_clear(&c->out);
        c->out_pos = 0;
        if (c->closing) conn_kill(r, c);
    }
}

// Whether to take more from a connection: not while those it writes to are
// behind, so that queues stay bounded however fast a sender is.
static bool conn_may_read(const Relay *r, const Conn *c) {
    if (c->closing) return false;
    usize limit = r->cfg.queue_bytes;
    // Its own answers too: one that asks (a ping has a pong) and never reads fills no memory.
    if (conn_queued(c) >= limit) return false;
    if (c->step != CONN_OPEN || !c->room) return true;
    if (c->room->host != c) return !c->room->host || conn_queued(c->room->host) < limit;
    for (usize i = 0; i < c->room->guests.len; i++)
        if (conn_queued(c->room->guests.items[i]) >= limit) return false;
    return true;
}

static void sweep(Relay *r, u64 now) {
    if (atomic_exchange(&r->drop, false))
        for (usize i = 0; i < r->conns.len; i++) conn_kill(r, r->conns.items[i]);
    for (usize i = 0; i < r->conns.len; i++) {
        Conn *c = r->conns.items[i];
        if (c->dead) continue;
        bool slow_start = c->step != CONN_OPEN &&
                          now - c->since_ns > (c->adopted ? ADOPTED_HANDSHAKE_NS : HANDSHAKE_NS);
        bool silent = now - c->heard_ns > (u64)r->cfg.silence_ms * 1000000ull;
        bool stalled = conn_queued(c) > 0 && now - c->moved_ns > STALL_NS;
        if (slow_start || silent || stalled) conn_kill(r, c);
    }
    for (usize i = r->conns.len; i-- > 0;) {
        Conn *c = r->conns.items[i];
        if (!c->dead) continue;
        close(c->fd);
        array_free(&c->in);
        array_free(&c->out);
        free(c);
        array_remove(&r->conns, i);
    }
    for (usize i = r->rooms.len; i-- > 0;) {
        Room *room = r->rooms.items[i];
        if (room->host || now - room->empty_since_ns < (u64)r->cfg.room_idle_ms * 1000000ull)
            continue;
        array_free(&room->guests);
        free(room);
        array_remove(&r->rooms, i);
    }
    atomic_store(&r->room_count, (u32)r->rooms.len);
    atomic_store(&r->conn_count, (u32)r->conns.len);
}

void relay_step(Relay *r, int timeout_ms) {
    array_clear(&r->polls);
    bool room_left = r->conns.len < r->cfg.max_connections;
    array_push(&r->polls, ((struct pollfd){r->wake_r, POLLIN, 0}));
    array_push(&r->polls, ((struct pollfd){room_left ? r->listen_fd : -1, POLLIN, 0}));
    usize count = r->conns.len;
    for (usize i = 0; i < count; i++) {
        Conn *c = r->conns.items[i];
        short events = (short)((conn_may_read(r, c) ? POLLIN : 0) | (conn_queued(c) ? POLLOUT : 0));
        array_push(&r->polls, ((struct pollfd){c->fd, events, 0}));
    }
    // Never longer than a second: timeouts are looked at in between.
    int n = poll(r->polls.items, (nfds_t)r->polls.len, CLAMP(timeout_ms, 0, 1000));
    u64 now = os_now_ns();
    if (n > 0) {
        if (r->polls.items[0].revents) {
            char buf[64];
            while (read(r->wake_r, buf, sizeof buf) > 0) {
            }
        }
        for (usize i = 0; i < count; i++) {
            Conn *c = r->conns.items[i];
            short got = r->polls.items[2 + i].revents;
            if (c->dead || !got) continue;
            if (got & POLLOUT) conn_write(r, c);
            if (!c->dead && (got & (POLLIN | POLLHUP | POLLERR))) {
                if (got & POLLIN)
                    conn_read(r, c);
                else if (!(r->polls.items[2 + i].events & POLLIN))
                    conn_kill(r, c); // hung up while we were not reading
            }
        }
        if (r->polls.items[1].revents) {
            int fd;
            while (r->conns.len < r->cfg.max_connections &&
                   (fd = socket_accept(r->listen_fd)) >= 0) {
                Conn *c = calloc(1, sizeof *c);
                ASSERT(c);
                c->fd = fd;
                c->since_ns = c->heard_ns = c->moved_ns = now;
                array_push(&r->conns, c);
            }
        }
    }
    // What was queued by this round goes out without waiting for the next.
    for (usize i = 0; i < r->conns.len; i++) {
        Conn *c = r->conns.items[i];
        if (!c->dead && conn_queued(c)) conn_write(r, c);
    }
    sweep(r, os_now_ns()); // later than every time stamp taken in this round
}

void relay_adopt(Relay *r, int fd) {
    ASSERT(!r->threaded);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    Conn *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->fd = fd;
    c->adopted = true;
    c->since_ns = c->heard_ns = c->moved_ns = os_now_ns();
    array_push(&r->conns, c);
    atomic_store(&r->conn_count, (u32)r->conns.len);
}

static void *relay_thread(void *arg) {
    Relay *r = arg;
    while (!atomic_load(&r->stop)) relay_step(r, 200);
    return NULL;
}

void relay_start(Relay *r) {
    ASSERT(!r->threaded);
    r->threaded = true;
    ASSERT(pthread_create(&r->thread, NULL, relay_thread, r) == 0);
}

static void relay_poke(Relay *r) {
    char c = 0;
    while (write(r->wake_w, &c, 1) < 0 && errno == EINTR) {
    }
}

void relay_drop_all(Relay *r) {
    atomic_store(&r->drop, true);
    relay_poke(r);
}

u32 relay_room_count(const Relay *r) {
    return atomic_load(&r->room_count);
}
u32 relay_connection_count(const Relay *r) {
    return atomic_load(&r->conn_count);
}

void relay_free(Relay *r) {
    if (!r) return;
    if (r->threaded) {
        atomic_store(&r->stop, true);
        relay_poke(r);
        pthread_join(r->thread, NULL);
    }
    for (usize i = 0; i < r->conns.len; i++) {
        Conn *c = r->conns.items[i];
        close(c->fd);
        array_free(&c->in);
        array_free(&c->out);
        free(c);
    }
    for (usize i = 0; i < r->rooms.len; i++) {
        array_free(&r->rooms.items[i]->guests);
        free(r->rooms.items[i]);
    }
    array_free(&r->conns);
    array_free(&r->rooms);
    array_free(&r->polls);
    close(r->listen_fd);
    close(r->wake_r);
    close(r->wake_w);
    free((char *)r->cfg.password);
    free(r);
}
