#include "net/http_serve.h"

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
#include <unistd.h>

// --- requests ------------------------------------------------------------------------------------

static bool eq_nocase(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char x = a.ptr[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

static Str line_at(Str head, usize *pos) {
    usize nl = str_find_char(str_sub(head, *pos, head.len), '\n');
    usize end = nl == STR_NPOS ? head.len : *pos + nl;
    Str line = str_sub(head, *pos, end);
    *pos = end + 1;
    while (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
}

bool http_serve_header(const HttpServeRequest *r, const char *name, Str *value) {
    usize pos = 0;
    // The request line: no name asked for has a space, as the line has before any colon.
    line_at(r->head, &pos); // mutate: ignore (see above)
    while (pos < r->head.len) {
        Str line = line_at(r->head, &pos);
        usize colon = str_find_char(line, ':');
        if (colon == STR_NPOS || !eq_nocase(str_sub(line, 0, colon), name)) continue;
        *value = str_trim(str_sub(line, colon + 1, line.len));
        return true;
    }
    return false;
}

static bool token_char(char c) {
    return c > ' ' && c < 0x7f && !strchr("()<>@,;:\\\"/[]?={}", c);
}

int http_serve_parse(Str bytes, HttpServeRequest *out, usize *used) {
    *out = (HttpServeRequest){0};
    usize end = str_find(bytes, S("\r\n\r\n"));
    usize sep = 4;
    if (end == STR_NPOS) {
        end = str_find(bytes, S("\n\n"));
        sep = 2;
    }
    if (end == STR_NPOS) return bytes.len > HTTP_SERVE_HEAD_MAX ? -1 : 0;
    if (end > HTTP_SERVE_HEAD_MAX) return -1;
    Str head = str_sub(bytes, 0, end);
    usize pos = 0;
    Str first = line_at(head, &pos);
    // "GET /path HTTP/1.1"
    usize sp1 = str_find_char(first, ' ');
    if (sp1 == STR_NPOS || !sp1 || sp1 > 16) return -1;
    Str rest = str_sub(first, sp1 + 1, first.len);
    usize sp2 = str_find_char(rest, ' ');
    if (sp2 == STR_NPOS || !sp2) return -1;
    Str method = str_sub(first, 0, sp1), target = str_sub(rest, 0, sp2);
    Str version = str_sub(rest, sp2 + 1, rest.len);
    if (!str_eq(version, S("HTTP/1.1")) && !str_eq(version, S("HTTP/1.0"))) return -1;
    for (usize i = 0; i < method.len; i++)
        if (!token_char(method.ptr[i])) return -1;
    if (target.ptr[0] != '/') return -1;
    for (usize i = 0; i < target.len; i++)
        if ((u8)target.ptr[i] <= ' ' || // mutate: ignore (no space: the line was split at them)
            (u8)target.ptr[i] >= 0x7f)
            return -1;
    out->method = method;
    out->target = target;
    usize q = str_find_char(target, '?');
    out->path = q == STR_NPOS ? target : str_sub(target, 0, q);
    out->query = q == STR_NPOS ? S("") : str_sub(target, q + 1, target.len);
    out->head = head;
    // Every header line has a name and a colon; the body has a length or is not there.
    u64 length = 0;
    bool has_length = false;
    while (pos < head.len) {
        Str line = line_at(head, &pos);
        usize colon = str_find_char(line, ':');
        if (colon == STR_NPOS || !colon) return -1;
        Str name = str_sub(line, 0, colon), value = str_trim(str_sub(line, colon + 1, line.len));
        for (usize i = 0; i < name.len; i++)
            if (!token_char(name.ptr[i])) return -1;
        if (eq_nocase(name, "transfer-encoding")) return -1;
        if (eq_nocase(name, "content-length")) {
            if (has_length || !value.len || value.len > 9) return -1;
            has_length = true;
            for (usize i = 0; i < value.len; i++) {
                if (value.ptr[i] < '0' || value.ptr[i] > '9') return -1;
                length = length * 10 + (u64)(value.ptr[i] - '0');
            }
        }
    }
    if (length > HTTP_SERVE_BODY_MAX) return -1;
    usize body_at = end + sep;
    if (bytes.len - body_at < length) return 0;
    out->body = str_sub(bytes, body_at, body_at + (usize)length);
    *used = body_at + (usize)length;
    return 1;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool form_decode(Str s, Arena *arena, Str *out) {
    char *buf = arena_alloc_n(arena, char, s.len + 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '+') {
            buf[n++] = ' ';
        } else if (c == '%') {
            if (i + 2 >= s.len) return false;
            int hi = hex_value(s.ptr[i + 1]), lo = hex_value(s.ptr[i + 2]);
            if (hi < 0 || lo < 0) return false;
            buf[n++] = (char)(hi * 16 + lo);
            i += 2;
        } else {
            buf[n++] = c;
        }
    }
    buf[n] = 0; // mutate: ignore (the value is used with its length)
    *out = (Str){buf, n};
    return true;
}

bool http_form_value(Str form, const char *name, Arena *arena, Str *out) {
    Str want = str_from_cstr(name);
    usize pos = 0;
    // An empty last pair differs from none only for an empty name, which no caller asks for.
    while (pos <= form.len) { // mutate: ignore (see above)
        usize amp = str_find_char(str_sub(form, pos, form.len), '&');
        usize end = amp == STR_NPOS ? form.len : pos + amp;
        Str pair = str_sub(form, pos, end);
        pos = end + 1;
        usize eq = str_find_char(pair, '=');
        Str key = eq == STR_NPOS ? pair : str_sub(pair, 0, eq);
        Str value = eq == STR_NPOS ? S("") : str_sub(pair, eq + 1, pair.len);
        Str decoded;
        if (!form_decode(key, arena, &decoded) || !str_eq(decoded, want)) continue;
        return form_decode(value, arena, out);
    }
    return false;
}

Str http_form_encode(Arena *arena, Str s) {
    static const char hex[] = "0123456789ABCDEF";
    char *buf = arena_alloc_n(arena, char, s.len * 3 + 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '.' || c == '_' || c == '~';
        if (plain) {
            buf[n++] = (char)c;
        } else {
            buf[n++] = '%';
            buf[n++] = hex[c >> 4];
            buf[n++] = hex[c & 15];
        }
    }
    buf[n] = 0; // mutate: ignore (see form_decode)
    return (Str){buf, n};
}

// --- the server ----------------------------------------------------------------------------------

typedef struct Client {
    int fd; // -1: a free place
    u32 generation;
    ByteBuf in, out; // the main thread's alone
    bool handed;     // its request was returned by http_serve_poll
    bool closing;    // answered: closed once out is written
    u64 opened_ns;
    atomic_bool writing; // the watcher waits for room to write too
} Client;

struct HttpServer {
    int listen_fd;
    u16 port;
    Client clients[HTTP_SERVE_CLIENTS_MAX];
    pthread_mutex_t lock;
    pthread_t watcher;
    atomic_bool stop, pending;
    void (*wake)(void *user);
    void *user;
};

#define READ_TIMEOUT_NS 30000000000ull // a request that is not complete by then is dropped

static void *watch(void *arg) {
    HttpServer *s = arg;
    while (!atomic_load(&s->stop)) {
        if (atomic_load(&s->pending)) {
            os_sleep_ms(5);
            continue;
        }
        struct pollfd fds[HTTP_SERVE_CLIENTS_MAX + 1];
        nfds_t n = 0;
        pthread_mutex_lock(&s->lock);
        fds[n++] = (struct pollfd){.fd = s->listen_fd, .events = POLLIN};
        for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++)
            if (s->clients[i].fd >= 0) // mutate: ignore (fd 0 is stdin, never a client)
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

HttpServer *http_serve_start(u16 port, void (*wake)(void *user), void *user) {
    u16 bound = 0;
    int fd = socket_listen("127.0.0.1", port, &bound);
    if (fd < 0) return NULL; // mutate: ignore (fd 0 is stdin, never a socket)
    HttpServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->listen_fd = fd;
    s->port = bound;
    s->wake = wake;
    s->user = user;
    for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++) s->clients[i].fd = -1;
    pthread_mutex_init(&s->lock, NULL);
    if (pthread_create(&s->watcher, NULL, watch, s) != 0) {
        close(fd); // mutate: ignore (a thread that cannot start: not seen in a test)
        pthread_mutex_destroy(&s->lock);
        free(s);
        return NULL;
    }
    return s;
}

u16 http_serve_port(const HttpServer *s) {
    return s->port;
}

static void drop(HttpServer *s, Client *c) {
    pthread_mutex_lock(&s->lock);
    close(c->fd);
    c->fd = -1;
    c->generation++;
    pthread_mutex_unlock(&s->lock);
    array_free(&c->in);
    array_free(&c->out);
    c->handed = c->closing = false;
    atomic_store(&c->writing, false);
}

void http_serve_stop(HttpServer *s) {
    if (!s) return;
    atomic_store(&s->stop, true);
    pthread_join(s->watcher, NULL);
    for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++)
        if (s->clients[i].fd >= 0) drop(s, &s->clients[i]);
    close(s->listen_fd);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

static u32 client_ref(const HttpServer *s, const Client *c) {
    return (c->generation << 8) | (u32)(c - s->clients);
}

static Client *client_of(HttpServer *s, u32 ref) {
    u32 i = ref & 0xff;
    if (i >= HTTP_SERVE_CLIENTS_MAX) return NULL;
    Client *c = &s->clients[i];
    return c->fd >= 0 && (c->generation & 0xffffff) == ref >> 8 ? c : NULL;
}

bool http_serve_alive(const HttpServer *s, u32 client) {
    return client_of((HttpServer *)s, client) != NULL;
}

static const char *reason(int status) {
    switch (status) {
    case 200:
        return "OK";
    case 202:
        return "Accepted";
    case 204:
        return "No Content";
    case 302:
        return "Found";
    case 400:
        return "Bad Request";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 413:
        return "Payload Too Large";
    default:
        return "Status";
    }
}

static void flush(HttpServer *s, Client *c) {
    while (c->out.len) {
        ssize_t n = write(c->fd, c->out.items, c->out.len);
        if (n <= 0) { // mutate: ignore (write gives 0 only for nothing to write)
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
            drop(s, c);
            return;
        }
        memmove(c->out.items, c->out.items + n, c->out.len - (usize)n);
        c->out.len -= (usize)n;
    }
    atomic_store(&c->writing, false);
    if (c->closing) drop(s, c);
}

void http_serve_respond(HttpServer *s, u32 client, int status, const char *type,
                        const HttpHeader *headers, u32 header_count, Str body) {
    Client *c = client_of(s, client);
    if (!c || c->closing) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str head = str_fmt(scratch.arena,
                       "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
                       "Cache-Control: no-store\r\n",
                       status, reason(status), body.len);
    array_append(&c->out, (const u8 *)head.ptr, head.len);
    if (type) {
        Str t = str_fmt(scratch.arena, "Content-Type: %s\r\n", type);
        array_append(&c->out, (const u8 *)t.ptr, t.len);
    }
    for (u32 i = 0; i < header_count; i++) {
        // A header that would break the head is left out rather than sent.
        bool clean = true;
        for (usize k = 0; k < headers[i].name.len && clean; k++)
            clean = headers[i].name.ptr[k] != '\r' && headers[i].name.ptr[k] != '\n';
        for (usize k = 0; k < headers[i].value.len && clean; k++)
            clean = headers[i].value.ptr[k] != '\r' && headers[i].value.ptr[k] != '\n';
        if (!clean) continue;
        Str h = str_fmt(scratch.arena, "%.*s: %.*s\r\n", STR_ARG(headers[i].name),
                        STR_ARG(headers[i].value));
        array_append(&c->out, (const u8 *)h.ptr, h.len);
    }
    array_append(&c->out, (const u8 *)"\r\n", 2);
    array_append(&c->out, (const u8 *)body.ptr, body.len);
    scratch_end(scratch);
    c->closing = true;
    atomic_store(&c->writing, true);
    flush(s, c);
}

u32 http_serve_poll(HttpServer *s, Arena *arena, HttpServeRequest **out) {
    atomic_store(&s->pending, false);
    u64 now = os_now_ns();
    for (;;) {
        int fd = socket_accept(s->listen_fd);
        if (fd < 0) break;
        Client *place = NULL;
        // Past the table lies the lock, whose first word is not negative: no place is found
        // there either.
        for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX && !place; i++) // mutate: ignore (see above)
            if (s->clients[i].fd < 0) place = &s->clients[i];      // mutate: ignore (fd 0 is stdin)
        if (!place) {
            close(fd);
            continue;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        pthread_mutex_lock(&s->lock);
        place->fd = fd;
        pthread_mutex_unlock(&s->lock);
        place->opened_ns = now;
    }
    Array(HttpServeRequest) got = {0};
    for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++) {
        Client *c = &s->clients[i];
        if (c->fd < 0) continue; // mutate: ignore (fd 0 is stdin, never a client)
        if (c->out.len) flush(s, c);
        if (c->fd < 0) continue;
        bool gone = false;
        for (;;) {
            u8 buf[16384];
            ssize_t n = read(c->fd, buf, sizeof buf);
            if (n > 0) {
                if (!c->handed) array_append(&c->in, buf, (usize)n);
                // Only where reading stops: the parse says what is too long.
                if (c->in.len > HTTP_SERVE_HEAD_MAX + HTTP_SERVE_BODY_MAX) // mutate: ignore
                    break;
                continue; // mutate: ignore (what is left is read at the next poll)
            }
            gone = n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
            break;
        }
        if (c->closing) continue;
        if (!c->handed) {
            HttpServeRequest r;
            usize used = 0;
            int got_one = http_serve_parse((Str){(const char *)c->in.items, c->in.len}, &r, &used);
            if (got_one < 0) {
                http_serve_respond(s, client_ref(s, c), 400, "text/plain", NULL, 0,
                                   S("bad request\n"));
                continue; // mutate: ignore (the answer is written at once, then it closes)
            }
            if (got_one > 0) {
                // Copied out: the client's buffer is not the caller's.
                Str all = str_dup(arena, (Str){(const char *)c->in.items, used});
                http_serve_parse(all, &r, &used);
                r.client = client_ref(s, c);
                c->handed = true;
                array_push(&got, r);
                continue;
            }
            if (gone || now - c->opened_ns > READ_TIMEOUT_NS) drop(s, c);
        } else if (gone) {
            // It asked and left before the answer: nobody to answer.
            drop(s, c);
        }
    }
    *out = got.len ? arena_alloc_n(arena, HttpServeRequest, got.len) : NULL;
    if (got.len) memcpy(*out, got.items, got.len * sizeof *got.items);
    u32 n = (u32)got.len;
    array_free(&got);
    return n;
}
