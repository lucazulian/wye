#include "net/control.h"

#include "base/array.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- requests ------------------------------------------------------------------------------------

static Str id_text(Arena *arena, const JsonValue *id) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_write_value(&w, id);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

bool control_parse(Arena *arena, Str line, ControlRequest *out, int *code, Str *error) {
    *out = (ControlRequest){0};
    *code = 0;
    Str why = S("");
    if (line.len > CONTROL_LINE_MAX) {
        *code = CONTROL_INVALID_REQUEST;
        *error = S("the request is too long");
        return false;
    }
    const JsonValue *msg = json_parse(arena, line, &why);
    if (!msg) {
        *code = CONTROL_PARSE_ERROR;
        *error = str_fmt(arena, "not JSON: %.*s", (int)MIN(why.len, 200), why.ptr);
        return false;
    }
    const JsonValue *id = json_get(msg, "id");
    // Only a number or a string identifies a request here.
    if (id && (id->type == JSON_NUMBER || id->type == JSON_STRING) &&
        (id->type != JSON_STRING || id->string.len <= 200))
        out->id = id_text(arena, id);
    const JsonValue *method = json_get(msg, "method"), *params = json_get(msg, "params");
    if (msg->type != JSON_OBJECT || !out->id.len ||
        !str_eq(json_str(json_get(msg, "jsonrpc"), S("")), S("2.0")) || !method ||
        method->type != JSON_STRING || !method->string.len || method->string.len > 100 ||
        !utf8_valid(method->string)) {
        *code = CONTROL_INVALID_REQUEST;
        *error = S("a request is {\"jsonrpc\":\"2.0\",\"id\":...,\"method\":\"...\"}");
        return false;
    }
    if (params && params->type != JSON_OBJECT && params->type != JSON_NULL) {
        *code = CONTROL_INVALID_PARAMS;
        *error = S("params has to be an object");
        return false;
    }
    out->method = method->string;
    out->params = params && params->type == JSON_OBJECT ? params : json_parse(arena, S("{}"), NULL);
    return true;
}

Str control_socket_path(Arena *arena, Str root, bool make) {
    const char *runtime = getenv("XDG_RUNTIME_DIR"), *tmp = getenv("TMPDIR");
    const char *base = runtime && *runtime ? runtime : tmp && *tmp ? tmp : "/tmp";
    usize n = strlen(base);
    while (n > 1 && base[n - 1] == '/') n--;
    Str dir = str_fmt(arena, "%.*s/wye-%u", (int)n, base, (unsigned)getuid());
    // In a shared /tmp anybody can make the folder first, and then owns what is in it.
    char *d = str_cstr(arena, dir);
    struct stat st;
    if (!os_private_dir(d, make) && (make || lstat(d, &st) == 0)) return S("");
    return str_fmt(arena, "%.*s/%016llx.sock", STR_ARG(dir), (unsigned long long)str_hash(root));
}

// --- the server ----------------------------------------------------------------------------------

typedef struct Client {
    int fd; // -1: a free place
    u32 generation;
    ByteBuf in, out;     // the main thread's alone
    atomic_bool writing; // out holds something: the watcher waits for room to write too
} Client;

struct ControlServer {
    int listen_fd;
    char *path;
    Client clients[CONTROL_CLIENTS_MAX];
    pthread_mutex_t lock; // the descriptors, between the watcher and the main thread
    pthread_t watcher;
    atomic_bool stop, pending;
    void (*wake)(void *user);
    void *user;
};

// Waits for something to read and wakes the main thread, which then reads it; then waits until
// it has, so that one arrival wakes it once.
static void *watch(void *arg) {
    ControlServer *s = arg;
    while (!atomic_load(&s->stop)) {
        if (atomic_load(&s->pending)) {
            os_sleep_ms(5);
            continue;
        }
        struct pollfd fds[CONTROL_CLIENTS_MAX + 1];
        nfds_t n = 0;
        pthread_mutex_lock(&s->lock);
        fds[n++] = (struct pollfd){.fd = s->listen_fd, .events = POLLIN};
        for (u32 i = 0; i < CONTROL_CLIENTS_MAX; i++)
            if (s->clients[i].fd >= 0)
                fds[n++] = (struct pollfd){
                    .fd = s->clients[i].fd,
                    .events = POLLIN | (atomic_load(&s->clients[i].writing) ? POLLOUT : 0)};
        pthread_mutex_unlock(&s->lock);
        int r = poll(fds, n, 100);
        if (r > 0 && !atomic_load(&s->stop)) {
            atomic_store(&s->pending, true);
            if (s->wake) s->wake(s->user);
        }
    }
    return NULL;
}

ControlServer *control_listen(const char *path, void (*wake)(void *user), void *user, Str *error,
                              Arena *arena) {
    int fd = socket_listen_unix(path);
    if (fd < 0) {
        *error = str_fmt(arena, "%s: %s", path,
                         errno == EADDRINUSE ? "another Wye answers there" : strerror(errno));
        return NULL;
    }
    ControlServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->listen_fd = fd;
    s->path = strdup(path);
    s->wake = wake;
    s->user = user;
    for (u32 i = 0; i < CONTROL_CLIENTS_MAX; i++) s->clients[i].fd = -1;
    pthread_mutex_init(&s->lock, NULL);
    if (pthread_create(&s->watcher, NULL, watch, s) != 0) {
        close(fd);
        unlink(path);
        free(s->path);
        pthread_mutex_destroy(&s->lock);
        free(s);
        *error = S("no thread can be started");
        return NULL;
    }
    return s;
}

static void drop(ControlServer *s, Client *c) {
    pthread_mutex_lock(&s->lock);
    close(c->fd);
    c->fd = -1;
    c->generation++;
    pthread_mutex_unlock(&s->lock);
    array_free(&c->in);
    array_free(&c->out);
    atomic_store(&c->writing, false);
}

void control_close(ControlServer *s) {
    if (!s) return;
    atomic_store(&s->stop, true);
    pthread_join(s->watcher, NULL);
    for (u32 i = 0; i < CONTROL_CLIENTS_MAX; i++)
        if (s->clients[i].fd >= 0) drop(s, &s->clients[i]);
    close(s->listen_fd);
    unlink(s->path);
    free(s->path);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

static u32 client_ref(const ControlServer *s, const Client *c) {
    return (c->generation << 8) | (u32)(c - s->clients);
}

static Client *client_of(const ControlServer *s, u32 ref) {
    u32 i = ref & 0xff;
    if (i >= CONTROL_CLIENTS_MAX) return NULL;
    Client *c = (Client *)&s->clients[i];
    // A reference keeps the low 24 bits of the generation: compared as kept.
    return c->fd >= 0 && (c->generation & 0xffffff) == ref >> 8 ? c : NULL;
}

bool control_client_alive(const ControlServer *s, u32 client) {
    return client_of(s, client) != NULL;
}

static void send_line(ControlServer *s, u32 client, Str json) {
    Client *c = client_of(s, client);
    // A client that reads nothing is not given more than a few answers' worth.
    if (!c || c->out.len + json.len > 4 * CONTROL_LINE_MAX) return;
    array_append(&c->out, (const u8 *)json.ptr, json.len);
    array_push(&c->out, '\n');
    atomic_store(&c->writing, true);
}

void control_reply(ControlServer *s, u32 client, Str id, Str result) {
    ArenaMark scratch = scratch_begin(NULL);
    send_line(s, client,
              str_fmt(scratch.arena, "{\"jsonrpc\":\"2.0\",\"id\":%.*s,\"result\":%.*s}",
                      STR_ARG(id), STR_ARG(result)));
    scratch_end(scratch);
}

void control_fail(ControlServer *s, u32 client, Str id, int code, Str message) {
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    if (id.len)
        json_write_raw(&w, id);
    else
        json_write_null(&w);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, code);
    json_key(&w, "message");
    message.len = utf8_valid_prefix(message);
    json_write_str(&w, message);
    json_end_object(&w);
    json_end_object(&w);
    send_line(s, client, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}

static void flush(ControlServer *s, Client *c) {
    while (c->out.len) {
        ssize_t n = write(c->fd, c->out.items, c->out.len);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
            drop(s, c);
            return;
        }
        memmove(c->out.items, c->out.items + n, c->out.len - (usize)n);
        c->out.len -= (usize)n;
    }
    atomic_store(&c->writing, false);
}

u32 control_poll(ControlServer *s, Arena *arena, ControlRequest **out) {
    atomic_store(&s->pending, false);
    for (;;) {
        int fd = socket_accept(s->listen_fd);
        if (fd < 0) break;
        Client *free_place = NULL;
        for (u32 i = 0; i < CONTROL_CLIENTS_MAX && !free_place; i++)
            if (s->clients[i].fd < 0) free_place = &s->clients[i];
        if (!free_place) {
            close(fd); // too many at once
            continue;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        pthread_mutex_lock(&s->lock);
        free_place->fd = fd;
        pthread_mutex_unlock(&s->lock);
    }
    Array(ControlRequest) got = {0};
    for (u32 i = 0; i < CONTROL_CLIENTS_MAX; i++) {
        Client *c = &s->clients[i];
        if (c->fd < 0) continue;
        u8 buf[16384];
        bool gone = false;
        for (;;) {
            ssize_t n = read(c->fd, buf, sizeof buf);
            if (n > 0) {
                array_append(&c->in, buf, (usize)n);
                // A client that never stops writing is not read for ever: past the longest
                // line there is enough to answer, or to refuse below.
                if (c->in.len > CONTROL_LINE_MAX) break;
                continue;
            }
            gone = n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
            break;
        }
        u32 ref = client_ref(s, c);
        usize start = 0;
        for (usize k = 0; k < c->in.len; k++) {
            if (c->in.items[k] != '\n') continue;
            Str line = str_trim((Str){(const char *)c->in.items + start, k - start});
            start = k + 1;
            if (!line.len) continue;
            ControlRequest r;
            int code;
            Str why;
            // Copied out of the client's buffer first: the request points into its text.
            if (control_parse(arena, str_dup(arena, line), &r, &code, &why)) {
                r.client = ref;
                array_push(&got, r);
            } else {
                control_fail(s, ref, r.id, code, why);
            }
        }
        if (start) {
            memmove(c->in.items, c->in.items + start, c->in.len - start);
            c->in.len -= start;
        }
        if (c->in.len > CONTROL_LINE_MAX) {
            control_fail(s, ref, S(""), CONTROL_INVALID_REQUEST, S("the request is too long"));
            flush(s, c);
            if (c->fd >= 0) drop(s, c);
            continue;
        }
        flush(s, c);
        if (gone && c->fd >= 0) drop(s, c);
    }
    ControlRequest *list = arena_alloc_n(arena, ControlRequest, got.len + 1);
    if (got.len) memcpy(list, got.items, got.len * sizeof *list);
    u32 n = (u32)got.len;
    array_free(&got);
    *out = list;
    return n;
}

// --- the client ----------------------------------------------------------------------------------

bool control_call(const char *path, Str method, Str params, u32 timeout_ms, Arena *arena,
                  Str *result, Str *error, int *code) {
    *code = -1;
    *result = S("");
    int fd = socket_connect_unix(path);
    if (fd < 0) {
        *error = str_fmt(arena, "no Wye answers at %s (%s)", path, strerror(errno));
        return false;
    }
    ByteBuf req = {0};
    JsonWriter w = json_writer(&req);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_int(&w, 1);
    json_key(&w, "method");
    json_write_str(&w, method);
    json_key(&w, "params");
    json_write_raw(&w, params.len ? params : S("{}"));
    json_end_object(&w);
    array_push(&req, '\n');
    u64 deadline = timeout_ms ? os_now_ns() + (u64)timeout_ms * 1000000ull : 0;
    usize sent = 0;
    ByteBuf in = {0};
    bool ok = false, done = false;
    while (!done) {
        u64 now = os_now_ns();
        if (deadline && now >= deadline) {
            *error = S("Wye did not answer in time");
            break;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN | (sent < req.len ? POLLOUT : 0)};
        int wait = deadline ? (int)MIN((deadline - now) / 1000000ull + 1, 1000ull) : 1000;
        if (poll(&p, 1, wait) < 0 && errno != EINTR) {
            *error = S("the connection failed");
            break;
        }
        if ((p.revents & POLLOUT) && sent < req.len) {
            ssize_t n = write(fd, req.items + sent, req.len - sent);
            if (n > 0) sent += (usize)n;
        }
        if (p.revents & (POLLIN | POLLHUP | POLLERR)) {
            u8 buf[16384];
            ssize_t n = read(fd, buf, sizeof buf);
            if (n > 0) {
                array_append(&in, buf, (usize)n);
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                *error = S("Wye closed the connection");
                break;
            }
            usize nl = str_find_char((Str){(const char *)in.items, in.len}, '\n');
            if (nl != STR_NPOS) {
                done = true;
                const JsonValue *msg = json_parse(arena, (Str){(const char *)in.items, nl}, NULL);
                const JsonValue *err = json_get(msg, "error"), *res = json_get(msg, "result");
                if (err) {
                    *code = (int)json_int(json_get(err, "code"), CONTROL_FAILED);
                    *error = str_dup(arena, json_str(json_get(err, "message"), S("failed")));
                } else if (res) {
                    *code = 0;
                    ByteBuf r = {0};
                    JsonWriter rw = json_writer(&r);
                    json_write_value(&rw, res);
                    *result = str_dup(arena, (Str){(const char *)r.items, r.len});
                    array_free(&r);
                    ok = true;
                } else {
                    *error = S("Wye's answer is not one");
                }
            }
            if (in.len > CONTROL_LINE_MAX) {
                *error = S("Wye's answer is too long");
                break;
            }
        }
    }
    array_free(&req);
    array_free(&in);
    close(fd);
    return ok;
}
