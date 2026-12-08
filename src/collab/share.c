#include "collab/share.h"

#include "base/utf8.h"
#include "platform/channel.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

// On the wire: u32 length of what follows, u8 kind, payload. Little endian.
enum {
    MSG_HELLO = 1, // u32 magic, u32 replica for the guest, u32 name length, name, base text
    MSG_OP = 2,    // one encoded operation
    MSG_READY = 3, // the host has sent its whole history
};
#define SHARE_MAGIC 0x31657957u // "Wye1"
#define SHARE_MAX_MESSAGE MB(512)

struct Share {
    bool host;
    char *path; // host: the socket file to remove
    int listen_fd;
    u32 next_replica;
    Buffer *buf;
    char *name;
    Channel *ch;
    ByteBuf in;
    ShareState state;
    u64 received;
    void (*wake)(void *);
    void *user;
};

static void put_u32(ByteBuf *b, u32 v) {
    u8 bytes[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    array_append(b, bytes, 4);
}

static u32 get_u32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void send_message(Share *s, u8 kind, const ByteBuf *payload) {
    ByteBuf head = {0};
    put_u32(&head, 1 + (u32)payload->len);
    array_push(&head, kind);
    channel_send(s->ch, head.items, head.len);
    channel_send(s->ch, payload->items, payload->len);
    array_free(&head);
}

static void send_op(void *user, const Operation *op) {
    Share *s = user;
    if (!s->ch) return;
    ByteBuf b = {0};
    op_encode(op, &b);
    send_message(s, MSG_OP, &b);
    array_free(&b);
}

static bool socket_address(struct sockaddr_un *addr, const char *path) {
    memset(addr, 0, sizeof *addr);
    addr->sun_family = AF_UNIX;
    if (strlen(path) >= sizeof addr->sun_path) {
        errno = ENAMETOOLONG;
        return false;
    }
    memcpy(addr->sun_path, path, strlen(path));
    return true;
}

static int connect_to(const char *path) {
    struct sockaddr_un addr;
    if (!socket_address(&addr, path)) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    return fd;
}

Share *share_host(const char *path, Buffer *buf, Str name, void (*wake)(void *), void *user) {
    struct sockaddr_un addr;
    if (!socket_address(&addr, path)) return NULL;
    struct stat st;
    if (lstat(path, &st) == 0 && S_ISSOCK(st.st_mode)) {
        // Left behind by a host that crashed, unless somebody answers.
        int fd = connect_to(path);
        if (fd >= 0) {
            close(fd);
            errno = EADDRINUSE;
            return NULL;
        }
        unlink(path);
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return NULL;
    mode_t old = umask(077); // only this user may connect
    bool ok = bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0;
    int err = errno;
    umask(old);
    if (!ok || listen(fd, 4) != 0) {
        if (ok) err = errno;
        close(fd);
        errno = err;
        return NULL;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    Share *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->host = true;
    s->path = strdup(path);
    s->listen_fd = fd;
    s->next_replica = buf_replica(buf) + 1;
    s->buf = buf;
    s->name = strndup(name.ptr, name.len);
    s->wake = wake;
    s->user = user;
    buf_set_op_listener(buf, send_op, s);
    return s;
}

Share *share_join(const char *path, void (*wake)(void *), void *user) {
    int fd = connect_to(path);
    if (fd < 0) return NULL;
    Share *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->listen_fd = -1;
    s->wake = wake;
    s->user = user;
    s->ch = channel_open(fd, fd, wake, user);
    if (!s->ch) {
        close(fd);
        free(s);
        return NULL;
    }
    return s;
}

// A guest starts from the same base text and replays the whole history.
static void welcome(Share *s) {
    Str base = buf_base_text(s->buf);
    ByteBuf b = {0};
    put_u32(&b, SHARE_MAGIC);
    put_u32(&b, s->next_replica++);
    put_u32(&b, (u32)strlen(s->name));
    array_append(&b, (const u8 *)s->name, strlen(s->name));
    array_append(&b, (const u8 *)base.ptr, base.len);
    send_message(s, MSG_HELLO, &b);
    array_free(&b);
    for (usize i = 0; i < buf_op_count(s->buf); i++) send_op(s, buf_op(s->buf, i));
    send_message(s, MSG_READY, &b);
}

static bool handle(Share *s, u8 kind, const u8 *p, usize len) {
    if (kind == MSG_OP && s->buf) {
        usize used;
        Operation *op = op_decode(p, len, &used);
        bool ok = op && used == len && buf_apply(s->buf, op) != APPLY_INVALID;
        op_free(op);
        return ok;
    }
    if (kind == MSG_HELLO && !s->host && !s->buf && len >= 12) {
        u32 replica = get_u32(p + 4), name_len = get_u32(p + 8);
        if (get_u32(p) != SHARE_MAGIC || !replica || replica > REPLICA_MAX || name_len > len - 12)
            return false;
        Str name = {(const char *)p + 12, name_len};
        Str base = {name.ptr + name_len, len - 12 - name_len};
        if (!utf8_valid(name) || !utf8_valid(base)) return false;
        s->name = strndup(name.ptr, name.len);
        s->buf = buf_new(replica, base);
        return true;
    }
    if (kind == MSG_READY && !s->host && s->buf) {
        s->state = SHARE_CONNECTED;
        buf_set_op_listener(s->buf, send_op, s);
        return true;
    }
    return false;
}

static void disconnect(Share *s) {
    channel_close(s->ch, 0);
    s->ch = NULL;
    if (!s->host && s->state == SHARE_WAITING) {
        buf_free(s->buf); // half received: nobody has seen it
        s->buf = NULL;
    }
    array_clear(&s->in);
    s->state = s->host ? SHARE_WAITING : SHARE_CLOSED;
}

ShareState share_poll(Share *s) {
    if (s->host && !s->ch) {
        int fd = accept(s->listen_fd, NULL, NULL);
        if (fd < 0) return s->state;
        s->ch = channel_open(fd, fd, s->wake, s->user);
        if (!s->ch) {
            close(fd);
            return s->state;
        }
        s->state = SHARE_CONNECTED;
        welcome(s);
    }
    if (!s->ch) return s->state;
    bool open = channel_receive(s->ch, &s->in), ok = true;
    usize pos = 0;
    while (ok && s->in.len - pos >= 5) {
        const u8 *p = s->in.items + pos;
        u32 len = get_u32(p);
        if (len < 1 || len > SHARE_MAX_MESSAGE) {
            ok = false;
        } else if (s->in.len - pos - 4 >= len) {
            ok = handle(s, p[4], p + 5, len - 1);
            pos += 4 + (usize)len;
            s->received++;
        } else {
            break;
        }
    }
    if (pos) {
        memmove(s->in.items, s->in.items + pos, s->in.len - pos);
        s->in.len -= pos;
    }
    if (!open || !ok) disconnect(s);
    return s->state;
}

Buffer *share_buffer(const Share *s) {
    return s->host || s->state != SHARE_WAITING ? s->buf : NULL;
}
u64 share_received(const Share *s) {
    return s->received;
}
Str share_name(const Share *s) {
    return str_from_cstr(s->name ? s->name : "");
}

void share_free(Share *s) {
    if (!s) return;
    // A guest that never got as far as SHARE_CONNECTED never gave its buffer away.
    bool half_joined = !s->host && s->state == SHARE_WAITING;
    channel_close(s->ch, 200);
    if (s->buf && half_joined)
        buf_free(s->buf);
    else if (s->buf)
        buf_set_op_listener(s->buf, NULL, NULL);
    if (s->path) unlink(s->path);
    if (s->listen_fd >= 0) close(s->listen_fd);
    array_free(&s->in);
    free(s->path);
    free(s->name);
    free(s);
}
