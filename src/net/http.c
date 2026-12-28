#include "net/http.h"

#include "net/spawn.h"
#include "base/arena.h"
#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define CONNECT_TIMEOUT_MS 30000
#define DEFAULT_IDLE_MS 300000
#define INBOX_MAX MB(4) // the thread stops reading while the main thread is this far behind

// --- addresses --------------------------------------------------------------------

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool eq_nocase(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(a.ptr[i]) != lower(b[i])) return false;
    return true;
}

bool http_parse_url(Str url, HttpUrl *out) {
    memset(out, 0, sizeof *out);
    if (str_starts_with(url, S("https://"))) {
        out->https = true;
        url = str_sub(url, 8, url.len);
    } else if (str_starts_with(url, S("http://"))) {
        url = str_sub(url, 7, url.len);
    } else {
        return false;
    }
    for (usize i = 0; i < url.len; i++) {
        u8 c = (u8)url.ptr[i];
        if (c <= ' ' || c == 0x7f || c == '"' || c == '\\') return false;
    }
    usize slash = MIN(MIN(str_find_char(url, '/'), str_find_char(url, '?')), url.len);
    Str authority = str_sub(url, 0, slash), path = str_sub(url, slash, url.len);
    if (str_find_char(authority, '@') != STR_NPOS) return false; // no credentials in an address
    Str host = authority, port = S("");
    if (host.len && host.ptr[0] == '[') { // an IPv6 address
        usize close = str_find_char(host, ']');
        if (close == STR_NPOS) return false;
        port = str_sub(host, close + 1, host.len);
        host = str_sub(host, 1, close);
        if (port.len && port.ptr[0] != ':') return false;
        port = str_sub(port, 1, port.len);
    } else {
        usize colon = str_find_char(host, ':');
        if (colon != STR_NPOS) {
            port = str_sub(host, colon + 1, host.len);
            host = str_sub(host, 0, colon);
            if (!port.len) return false;
        }
    }
    if (!host.len || host.len >= sizeof out->host || path.len + 1 >= sizeof out->path) return false;
    u32 number = out->https ? 443 : 80;
    if (port.len) {
        number = 0;
        for (usize i = 0; i < port.len; i++) {
            if (port.ptr[i] < '0' || port.ptr[i] > '9' || number > 65535) return false;
            number = number * 10 + (u32)(port.ptr[i] - '0');
        }
        if (number == 0 || number > 65535) return false;
    }
    memcpy(out->host, host.ptr, host.len);
    out->port = (u16)number;
    if (!path.len || path.ptr[0] != '/') out->path[0] = '/';
    memcpy(out->path + strlen(out->path), path.ptr, path.len);
    return true;
}

// --- the response -------------------------------------------------------------------

void http_parser_init(HttpParser *p, u64 body_limit, HttpBodyFn on_body, void *user) {
    *p = (HttpParser){.body_limit = body_limit ? body_limit : HTTP_DEFAULT_BODY,
                      .on_body = on_body,
                      .user = user};
}

void http_parser_free(HttpParser *p) {
    array_free(&p->head);
    array_free(&p->line);
}

static bool fail(HttpParser *p, const char *why) {
    p->state = HTTP_FAILED;
    p->error = why;
    return false;
}

static Str trim_line(Str s) {
    while (s.len && (s.ptr[s.len - 1] == '\r' || s.ptr[s.len - 1] == '\n')) s.len--;
    return s;
}

// Calls back for each header line: false stops. Lines are already known to be well formed.
typedef bool (*HeaderFn)(void *user, Str name, Str value);
static void each_header(Str head, HeaderFn fn, void *user) {
    usize pos = MIN(str_find_char(head, '\n'), head.len - 1) + 1; // past the status line
    while (pos < head.len) {
        usize nl = str_find_char(str_sub(head, pos, head.len), '\n');
        usize end = nl == STR_NPOS ? head.len : pos + nl;
        Str line = trim_line(str_sub(head, pos, end));
        pos = end + 1;
        usize colon = str_find_char(line, ':');
        if (colon == STR_NPOS) continue;
        if (!fn(user, str_sub(line, 0, colon), str_trim(str_sub(line, colon + 1, line.len))))
            return;
    }
}

typedef struct Lookup {
    const char *name;
    Str value;
    u32 count;
    bool differ;
} Lookup;

static bool lookup_fn(void *user, Str name, Str value) {
    Lookup *l = user;
    if (!eq_nocase(name, l->name)) return true;
    if (l->count++ == 0)
        l->value = value;
    else if (!str_eq(l->value, value))
        l->differ = true;
    return true;
}

bool http_parser_header(const HttpParser *p, const char *name, Str *value) {
    if (!p->status) return false;
    Lookup l = {.name = name};
    each_header((Str){(const char *)p->head.items, p->head.len}, lookup_fn, &l);
    if (l.count) *value = l.value;
    return l.count > 0;
}

static bool is_token(char c) {
    return c > ' ' && c < 0x7f && !strchr("()<>@,;:\\\"/[]?={}", c);
}

static bool parse_head(HttpParser *p) {
    Str head = {(const char *)p->head.items, p->head.len};
    Str first = trim_line(str_sub(head, 0, MIN(str_find_char(head, '\n'), head.len)));
    // "HTTP/1.1 200 OK"
    if (first.len < 12 || !str_starts_with(first, S("HTTP/1.")) || first.ptr[7] < '0' ||
        first.ptr[7] > '9' || first.ptr[8] != ' ')
        return fail(p, "not an HTTP response");
    int status = 0;
    for (int i = 9; i < 12; i++) {
        if (first.ptr[i] < '0' || first.ptr[i] > '9') return fail(p, "not an HTTP response");
        status = status * 10 + (first.ptr[i] - '0');
    }
    if (status < 100 || (first.len > 12 && first.ptr[12] != ' '))
        return fail(p, "not an HTTP response");
    // Every header line is "name: value"; lines that continue another are not accepted.
    usize pos = first.len;
    while (pos < head.len && head.ptr[pos] != '\n') pos++;
    pos++;
    while (pos < head.len) {
        usize nl = str_find_char(str_sub(head, pos, head.len), '\n');
        usize end = nl == STR_NPOS ? head.len : pos + nl;
        Str line = trim_line(str_sub(head, pos, end));
        pos = end + 1;
        if (!line.len) continue; // the blank line that ends the head
        usize colon = str_find_char(line, ':');
        if (colon == STR_NPOS || colon == 0) return fail(p, "malformed header");
        for (usize i = 0; i < colon; i++)
            if (!is_token(line.ptr[i])) return fail(p, "malformed header");
        for (usize i = colon; i < line.len; i++)
            if ((u8)line.ptr[i] < ' ' && line.ptr[i] != '\t') return fail(p, "malformed header");
    }
    if (status < 200 && status != 101) {
        // "100 Continue" and its kind: the real response follows.
        array_clear(&p->head);
        return true;
    }
    p->status = status;
    Lookup te = {.name = "transfer-encoding"}, cl = {.name = "content-length"};
    each_header(head, lookup_fn, &te);
    each_header(head, lookup_fn, &cl);
    if (status == 204 || status == 304) {
        p->state = HTTP_DONE;
    } else if (te.count) {
        // Only "chunked" is understood; anything else cannot be delimited.
        if (!eq_nocase(te.value, "chunked") || te.differ)
            return fail(p, "unsupported transfer encoding");
        p->state = HTTP_CHUNK_SIZE;
        array_clear(&p->line);
    } else if (cl.count) {
        u64 n = 0;
        if (cl.differ || !cl.value.len || cl.value.len > 18)
            return fail(p, "malformed Content-Length");
        for (usize i = 0; i < cl.value.len; i++) {
            if (cl.value.ptr[i] < '0' || cl.value.ptr[i] > '9')
                return fail(p, "malformed Content-Length");
            n = n * 10 + (u64)(cl.value.ptr[i] - '0');
        }
        if (n > p->body_limit) return fail(p, "the response is too large");
        p->remaining = n;
        p->state = n ? HTTP_BODY_LENGTH : HTTP_DONE;
    } else {
        p->state = HTTP_BODY_CLOSE;
    }
    return true;
}

static bool emit(HttpParser *p, Str bytes) {
    if (bytes.len > p->body_limit - p->body_bytes) return fail(p, "the response is too large");
    p->body_bytes += bytes.len;
    if (p->on_body && bytes.len) p->on_body(p->user, bytes);
    return true;
}

static bool chunk_size(HttpParser *p) {
    Str line = trim_line((Str){(const char *)p->line.items, p->line.len});
    u64 n = 0;
    usize digits = 0;
    for (; digits < line.len; digits++) {
        char c = lower(line.ptr[digits]);
        u32 v;
        if (c >= '0' && c <= '9')
            v = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v = (u32)(c - 'a' + 10);
        else
            break;
        if (digits >= 15) return fail(p, "malformed chunk");
        n = n * 16 + v;
    }
    // After the size only spaces or ";extension" may follow.
    usize rest = digits;
    while (rest < line.len && (line.ptr[rest] == ' ' || line.ptr[rest] == '\t')) rest++;
    if (!digits || (rest < line.len && line.ptr[rest] != ';')) return fail(p, "malformed chunk");
    array_clear(&p->line);
    p->remaining = n;
    p->state = n ? HTTP_CHUNK_DATA : HTTP_TRAILERS;
    return true;
}

bool http_parser_feed(HttpParser *p, Str b) {
    usize i = 0;
    while (i < b.len) {
        switch (p->state) {
        case HTTP_HEAD: {
            u8 c = (u8)b.ptr[i++];
            if (p->head.len >= HTTP_MAX_HEAD) return fail(p, "the headers are too large");
            array_push(&p->head, c);
            usize n = p->head.len;
            const u8 *h = p->head.items;
            bool ends = c == '\n' && ((n >= 2 && h[n - 2] == '\n') ||
                                      (n >= 4 && h[n - 2] == '\r' && h[n - 3] == '\n'));
            if (n == 1 && c == '\n') return fail(p, "not an HTTP response");
            if (ends && !parse_head(p)) return false;
            break;
        }
        case HTTP_BODY_LENGTH:
        case HTTP_CHUNK_DATA: {
            usize n = (usize)MIN((u64)(b.len - i), p->remaining);
            if (!emit(p, str_sub(b, i, i + n))) return false;
            i += n;
            p->remaining -= n;
            if (!p->remaining) p->state = p->state == HTTP_CHUNK_DATA ? HTTP_CHUNK_END : HTTP_DONE;
            break;
        }
        case HTTP_BODY_CLOSE:
            if (!emit(p, str_sub(b, i, b.len))) return false;
            i = b.len;
            break;
        case HTTP_CHUNK_SIZE: {
            u8 c = (u8)b.ptr[i++];
            if (p->line.len >= HTTP_MAX_CHUNK_LINE) return fail(p, "malformed chunk");
            array_push(&p->line, c);
            if (c == '\n' && !chunk_size(p)) return false;
            break;
        }
        case HTTP_CHUNK_END: {
            // The line break after a chunk's data.
            char c = b.ptr[i++];
            if (c == '\r' && p->line.len == 0) {
                array_push(&p->line, '\r');
            } else if (c == '\n') {
                array_clear(&p->line);
                p->state = HTTP_CHUNK_SIZE;
            } else {
                return fail(p, "malformed chunk");
            }
            break;
        }
        case HTTP_TRAILERS: {
            // Header lines we have no use for, up to an empty one.
            u8 c = (u8)b.ptr[i++];
            if (p->line.len >= HTTP_MAX_TRAILERS) return fail(p, "the trailers are too large");
            array_push(&p->line, c);
            usize n = p->line.len;
            const u8 *l = p->line.items;
            if (c != '\n') break;
            bool empty = n == 1 || (n == 2 && l[0] == '\r') || l[n - 2] == '\n' ||
                         (n >= 3 && l[n - 2] == '\r' && l[n - 3] == '\n');
            if (empty) p->state = HTTP_DONE;
            break;
        }
        case HTTP_DONE:
            return true; // whatever follows is not ours
        case HTTP_FAILED:
            return false;
        }
    }
    return p->state != HTTP_FAILED;
}

bool http_parser_finish(HttpParser *p) {
    if (p->state == HTTP_BODY_CLOSE) p->state = HTTP_DONE;
    if (p->state == HTTP_DONE) return true;
    if (p->state != HTTP_FAILED)
        fail(p,
             p->state == HTTP_HEAD && !p->head.len ? "no response" : "the response was cut short");
    return false;
}

// --- server-sent events ---------------------------------------------------------------

void sse_init(SseParser *s, usize limit) {
    *s = (SseParser){.limit = limit ? limit : SSE_DEFAULT_EVENT};
}

void sse_free(SseParser *s) {
    array_free(&s->line);
    array_free(&s->data);
}

static void sse_line(SseParser *s, SseFn fn, void *user) {
    Str line = {(const char *)s->line.items, s->line.len};
    if (!line.len) {
        // A blank line ends the event.
        if (s->has_data && fn)
            fn(user, str_from_cstr(s->event),
               (Str){(const char *)s->data.items, s->data.len ? s->data.len - 1 : 0});
        array_clear(&s->data);
        s->event[0] = 0;
        s->has_data = false;
        return;
    }
    if (line.ptr[0] != ':') { // not a comment
        usize colon = MIN(str_find_char(line, ':'), line.len);
        Str field = str_sub(line, 0, colon), value = str_sub(line, colon + 1, line.len);
        if (value.len && value.ptr[0] == ' ') value = str_sub(value, 1, value.len);
        if (str_eq(field, S("data"))) {
            array_append(&s->data, (const u8 *)value.ptr, value.len);
            array_push(&s->data, '\n');
            s->has_data = true;
        } else if (str_eq(field, S("event"))) {
            usize n = MIN(value.len, sizeof s->event - 1);
            memcpy(s->event, value.ptr, n);
            s->event[n] = 0;
        } else if (str_eq(field, S("id")) && value.len < sizeof s->last_id &&
                   str_find_char(value, 0) == STR_NPOS) {
            memcpy(s->last_id, value.ptr, value.len);
            s->last_id[value.len] = 0;
        } else if (str_eq(field, S("retry")) && value.len && value.len <= 9) {
            u32 ms = 0;
            bool digits = true;
            for (usize i = 0; i < value.len && digits; i++) {
                digits = value.ptr[i] >= '0' && value.ptr[i] <= '9';
                ms = ms * 10 + (u32)(value.ptr[i] - '0');
            }
            if (digits) s->retry_ms = ms;
        }
    }
    array_clear(&s->line);
}

bool sse_feed(SseParser *s, Str bytes, SseFn fn, void *user) {
    for (usize i = 0; i < bytes.len && !s->failed; i++) {
        char c = bytes.ptr[i];
        if (c == '\n' && s->after_cr) { // the second half of "\r\n"
            s->after_cr = false;
            continue;
        }
        s->after_cr = c == '\r';
        if (c == '\r' || c == '\n') {
            sse_line(s, fn, user);
            array_clear(&s->line);
        } else if (s->line.len + s->data.len >= s->limit) {
            s->failed = true;
        } else {
            array_push(&s->line, (u8)c);
        }
    }
    return !s->failed;
}

// --- what is sent ---------------------------------------------------------------------

static void put(ByteBuf *out, Str s) {
    array_append(out, (const u8 *)s.ptr, s.len);
}

static void putf(ByteBuf *out, const char *fmt, ...) WYE_PRINTF(2, 3);
static void putf(ByteBuf *out, const char *fmt, ...) {
    char buf[8192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) array_append(out, (const u8 *)buf, MIN((usize)n, sizeof buf - 1));
}

// A header that held a line break would let a value add headers of its own.
static bool headers_ok(const HttpRequest *req) {
    for (const char *m = req->method ? req->method : ""; *m; m++)
        if (*m < 'A' || *m > 'Z') return false;
    if (!req->method || !*req->method) return false;
    for (u32 i = 0; i < req->header_count; i++) {
        Str name = req->headers[i].name, value = req->headers[i].value;
        if (!name.len || name.len > 200 || value.len > 4000) return false;
        for (usize k = 0; k < name.len; k++)
            if (!is_token(name.ptr[k])) return false;
        for (usize k = 0; k < value.len; k++)
            if ((u8)value.ptr[k] < ' ' || value.ptr[k] == 0x7f) return false;
    }
    return true;
}

bool http_build_request(const HttpRequest *req, const HttpUrl *url, ByteBuf *out) {
    if (!headers_ok(req)) return false;
    bool v6 = strchr(url->host, ':') != NULL;
    putf(out, "%s %s HTTP/1.1\r\nHost: %s%s%s", req->method, url->path, v6 ? "[" : "", url->host,
         v6 ? "]" : "");
    if (url->port != 80) putf(out, ":%u", url->port);
    put(out, S("\r\n"));
    for (u32 i = 0; i < req->header_count; i++)
        putf(out, "%.*s: %.*s\r\n", STR_ARG(req->headers[i].name), STR_ARG(req->headers[i].value));
    if (req->body.len || strcmp(req->method, "GET") != 0)
        putf(out, "Content-Length: %zu\r\n", req->body.len);
    put(out, S("Accept-Encoding: identity\r\nConnection: close\r\n\r\n"));
    put(out, req->body);
    return true;
}

// A value in curl's configuration format: in quotes, with \ and " escaped.
static void put_quoted(ByteBuf *out, Str s) {
    array_push(out, '"');
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '\\' || c == '"') array_push(out, '\\');
        if (c == '\t') {
            put(out, S("\\t"));
            continue;
        }
        array_push(out, (u8)c);
    }
    put(out, S("\"\n"));
}

bool http_build_curl_config(const HttpRequest *req, ByteBuf *out) {
    HttpUrl url;
    if (!headers_ok(req) || !http_parse_url(req->url, &url)) return false;
    put(out, S("url = "));
    put_quoted(out, req->url);
    putf(out, "request = \"%s\"\n", req->method);
    for (u32 i = 0; i < req->header_count; i++) {
        ArenaMark scratch = scratch_begin(NULL);
        put(out, S("header = "));
        put_quoted(out, str_fmt(scratch.arena, "%.*s: %.*s", STR_ARG(req->headers[i].name),
                                STR_ARG(req->headers[i].value)));
        scratch_end(scratch);
    }
    // No "Expect: 100-continue" round trip, no compression to undo, one response.
    put(out, S("header = \"Expect:\"\nheader = \"Accept-Encoding: identity\"\n"
               "header = \"Connection: close\"\n"));
    // The body comes on descriptor 3: it can be large, and the file names a
    // configuration may hold are not for the other side to choose.
    if (req->body.len) put(out, S("data-binary = \"@/dev/fd/3\"\n"));
    return true;
}

// --- a request on its thread -------------------------------------------------------------

struct HttpCall {
    HttpUrl url;
    char unix_socket[104]; // empty: the URL's host and port
    bool curl, bad;
    bool (*address_ok)(const u8 *bytes, bool v6);
    ByteBuf payload; // the request, or curl's configuration
    ByteBuf body;    // with curl: what goes to descriptor 3
    u32 idle_ms;
    pthread_t thread;
    bool started;
    int wake_r, wake_w; // interrupts the thread's poll()
    atomic_bool cancel;
    pthread_mutex_t mutex;
    ByteBuf in;         // guarded by mutex
    bool eof;           // guarded by mutex
    char io_error[256]; // guarded by mutex
    void (*wake)(void *user);
    void *user;
    // The main thread's half.
    HttpParser parser;
    ByteBuf taken;
    bool over;
    char error[256];
};

static void set_nonblocking(int fd) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

static bool cancelled(HttpCall *c) {
    return atomic_load(&c->cancel);
}

// Waits for fd to be ready. 1 ready, 0 timed out, -1 cancelled or failed.
static int wait_fd(HttpCall *c, int fd, short events, int timeout_ms) {
    for (;;) {
        struct pollfd p[2] = {{c->wake_r, POLLIN, 0}, {fd, events, 0}};
        int n = poll(p, 2, timeout_ms);
        if (cancelled(c)) return -1;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) return 0;
        if (p[1].revents) return 1;
    }
}

static bool write_all(HttpCall *c, int fd, const u8 *data, usize len) {
    usize pos = 0;
    while (pos < len) {
        ssize_t n = write(fd, data + pos, len - pos);
        if (n > 0) {
            pos += (usize)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (wait_fd(c, fd, POLLOUT, CONNECT_TIMEOUT_MS) <= 0) return false;
        } else {
            return false;
        }
    }
    return true;
}

static int connect_unix(HttpCall *c, char *err, usize cap) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", c->unix_socket);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s >= 0) {
        set_nonblocking(s);
#ifdef SO_NOSIGPIPE
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
        int r = connect(s, (struct sockaddr *)&addr, sizeof addr);
        if (r != 0 && (errno == EINPROGRESS || errno == EAGAIN)) {
            int ready = wait_fd(c, s, POLLOUT, CONNECT_TIMEOUT_MS);
            int so = ETIMEDOUT;
            socklen_t len = sizeof so;
            if (ready > 0) getsockopt(s, SOL_SOCKET, SO_ERROR, &so, &len);
            r = ready > 0 && so == 0 ? 0 : -1;
            errno = so;
        }
        if (r == 0) return s;
        int last = errno;
        close(s);
        errno = last;
    }
    if (!cancelled(c))
        snprintf(err, cap, "cannot connect to %s: %s", c->unix_socket, strerror(errno));
    return -1;
}

// Whether the request may reach this address (HttpRequest.address_ok).
static bool address_allowed(const HttpCall *c, const struct addrinfo *a) {
    if (!c->address_ok) return true;
    if (a->ai_family == AF_INET)
        return c->address_ok(
            (const u8 *)&((const struct sockaddr_in *)(const void *)a->ai_addr)->sin_addr, false);
    if (a->ai_family == AF_INET6)
        return c->address_ok(
            (const u8 *)&((const struct sockaddr_in6 *)(const void *)a->ai_addr)->sin6_addr, true);
    return false;
}

// The addresses of the URL's host. NULL, with why, when there are none.
static struct addrinfo *resolve(HttpCall *c, char *err, usize cap) {
    char port[8];
    snprintf(port, sizeof port, "%u", c->url.port);
    struct addrinfo hints = {.ai_socktype = SOCK_STREAM, .ai_family = AF_UNSPEC}, *list = NULL;
    // "localhost" must not depend on a resolver being reachable.
    const char *host = !strcmp(c->url.host, "localhost") ? "127.0.0.1" : c->url.host;
    int rc = getaddrinfo(host, port, &hints, &list);
    if (rc != 0) {
        snprintf(err, cap, "cannot find %s: %s", c->url.host, gai_strerror(rc));
        return NULL;
    }
    return list;
}

static const char k_refused_address[] = "%s is at an address that is not reached";

// For curl: the first address of the host that may be reached, as a `resolve` line of its
// configuration, so that curl connects there and nowhere else. False, with why, when none may.
static bool pin_address(HttpCall *c, char *err, usize cap) {
    struct addrinfo *list = resolve(c, err, cap);
    if (!list) return false;
    bool pinned = false;
    for (struct addrinfo *a = list; a && !pinned; a = a->ai_next) {
        char text[INET6_ADDRSTRLEN] = "";
        if (!address_allowed(c, a) ||
            getnameinfo(a->ai_addr, a->ai_addrlen, text, sizeof text, NULL, 0, NI_NUMERICHOST))
            continue;
        // An address written as such needs no line: curl looks nothing up for it.
        if (!strchr(c->url.host, ':')) {
            ArenaMark scratch = scratch_begin(NULL);
            Str line = str_fmt(scratch.arena, "resolve = \"%s:%u:%s%s%s\"\n", c->url.host,
                               c->url.port, a->ai_family == AF_INET6 ? "[" : "", text,
                               a->ai_family == AF_INET6 ? "]" : "");
            array_append(&c->payload, (const u8 *)line.ptr, line.len);
            scratch_end(scratch);
        }
        pinned = true;
    }
    freeaddrinfo(list);
    if (!pinned) snprintf(err, cap, k_refused_address, c->url.host);
    return pinned;
}

static int connect_to(HttpCall *c, char *err, usize cap) {
    if (c->unix_socket[0]) return connect_unix(c, err, cap);
    struct addrinfo *list = resolve(c, err, cap);
    if (!list) return -1;
    int fd = -1, last = ECONNREFUSED;
    bool refused = false;
    for (struct addrinfo *a = list; a && fd < 0 && !cancelled(c); a = a->ai_next) {
        if (!address_allowed(c, a)) {
            refused = true;
            continue;
        }
        refused = false;
        int s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s < 0) continue;
        set_nonblocking(s);
#ifdef SO_NOSIGPIPE
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
        int r = connect(s, a->ai_addr, a->ai_addrlen);
        if (r != 0 && errno == EINPROGRESS) {
            int ready = wait_fd(c, s, POLLOUT, CONNECT_TIMEOUT_MS);
            int so = ETIMEDOUT;
            socklen_t len = sizeof so;
            if (ready > 0) getsockopt(s, SOL_SOCKET, SO_ERROR, &so, &len);
            r = ready > 0 && so == 0 ? 0 : -1;
            errno = so;
        }
        if (r == 0) {
            fd = s;
        } else {
            last = errno;
            close(s);
        }
    }
    freeaddrinfo(list);
    if (fd < 0 && refused && !cancelled(c))
        snprintf(err, cap, k_refused_address, c->url.host);
    else if (fd < 0 && !cancelled(c))
        snprintf(err, cap, "cannot connect to %s:%u: %s", c->url.host, c->url.port, strerror(last));
    return fd;
}

static void *call_thread(void *arg) {
    HttpCall *c = arg;
    char err[256] = "", curl_said[512] = "";
    usize said = 0;
    int rfd = -1, wfd = -1, efd = -1;
    pid_t pid = -1;
    // A write to a child that has gone must fail, not end the editor.
    sigset_t pipe_only;
    sigemptyset(&pipe_only);
    sigaddset(&pipe_only, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_only, NULL);

    bool sent = false;
    if (c->curl) {
        // -q first: the person's own curl configuration must not change what
        // comes out. The request itself arrives on stdin.
        char *argv[] = {"curl",
                        "-q",
                        "--http1.1",
                        "--raw",
                        "-i",
                        "-sS",
                        "-N",
                        "--suppress-connect-headers",
                        "--connect-timeout",
                        "30",
                        "--proto",
                        "=http,https",
                        "-K",
                        "-",
                        NULL};
        AiChild child;
        AiSpawn spec = {.argv = argv, .pipe_stderr = true, .extra_input = c->body.len > 0};
        if (c->address_ok && !pin_address(c, err, sizeof err)) {
            // Nowhere it may go: curl is not started.
        } else if (!ai_spawn(&spec, &child)) {
            snprintf(err, sizeof err, "cannot run curl: %s", strerror(errno));
        } else {
            pid = child.pid;
            rfd = child.out_fd;
            efd = child.err_fd;
            set_nonblocking(rfd);
            set_nonblocking(efd);
            set_nonblocking(child.in_fd);
            sent = write_all(c, child.in_fd, c->payload.items, c->payload.len);
            close(child.in_fd);
            if (child.extra_fd >= 0) {
                set_nonblocking(child.extra_fd);
                // curl may fail before it reads the body: that shows up below.
                if (sent) write_all(c, child.extra_fd, c->body.items, c->body.len);
                close(child.extra_fd);
            }
            sent = true;
        }
    } else {
        rfd = wfd = connect_to(c, err, sizeof err);
        if (rfd >= 0) {
            sent = write_all(c, wfd, c->payload.items, c->payload.len);
            if (!sent && !cancelled(c)) snprintf(err, sizeof err, "the connection was lost");
        }
    }

    static _Thread_local u8 buf[65536];
    // The idle time counts from the last byte of the response, not from the last time poll()
    // returned: a signal, or curl writing to stderr, would otherwise start it again each time.
    u64 heard = os_now_ns();
    while (sent && rfd >= 0 && !cancelled(c)) {
        pthread_mutex_lock(&c->mutex);
        bool room = c->in.len < INBOX_MAX;
        pthread_mutex_unlock(&c->mutex);
        u64 now = os_now_ns();
        if (!room) heard = now; // waiting for the main thread is not the server's silence
        u64 quiet_ms = (now - heard) / 1000000;
        if (quiet_ms >= c->idle_ms) {
            snprintf(err, sizeof err, "no answer for %u seconds", c->idle_ms / 1000);
            break;
        }
        struct pollfd p[3] = {
            {c->wake_r, POLLIN, 0}, {room ? rfd : -1, POLLIN, 0}, {efd, POLLIN, 0}};
        int n = poll(p, 3, room ? (int)(c->idle_ms - quiet_ms) : 20);
        if (n < 0 && errno != EINTR) break;
        if (n <= 0) continue;
        if (p[2].revents) {
            ssize_t got = read(efd, curl_said + said, sizeof curl_said - 1 - said);
            if (got > 0)
                said += (usize)got;
            else if (got == 0 || (errno != EAGAIN && errno != EINTR) ||
                     said >= sizeof curl_said - 1) {
                close(efd);
                efd = -1;
            }
        }
        if (p[1].revents) {
            ssize_t got = read(rfd, buf, sizeof buf);
            if (got > 0) {
                heard = os_now_ns();
                pthread_mutex_lock(&c->mutex);
                array_append(&c->in, buf, (usize)got);
                pthread_mutex_unlock(&c->mutex);
                c->wake(c->user);
            } else if (got == 0) {
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                snprintf(err, sizeof err, "the connection was lost: %s", strerror(errno));
                break;
            }
        }
    }
    if (rfd >= 0) close(rfd);
    if (pid > 0) {
        // Given up (cancelled, or the server went quiet): curl would wait for the server as
        // long as it keeps the connection, so it is not given time to leave by itself.
        bool given_up = cancelled(c) || err[0];
        if (given_up) kill(-pid, SIGKILL);
        int code = ai_reap(pid, given_up ? 0 : 2000);
        // What curl wrote before leaving says why.
        while (efd >= 0 && said < sizeof curl_said - 1) {
            ssize_t got = read(efd, curl_said + said, sizeof curl_said - 1 - said);
            if (got <= 0) break;
            said += (usize)got;
        }
        if (code != 0 && !cancelled(c) && !err[0]) {
            curl_said[said] = 0;
            char *nl = strchr(curl_said, '\n');
            if (nl) *nl = 0;
            snprintf(err, sizeof err, "%s", said ? curl_said : "curl failed");
        }
    }
    if (efd >= 0) close(efd);
    pthread_mutex_lock(&c->mutex);
    c->eof = true;
    snprintf(c->io_error, sizeof c->io_error, "%s", err);
    pthread_mutex_unlock(&c->mutex);
    c->wake(c->user);
    // What ai_spawn and the rest took from this thread's scratch arena goes with the thread.
    scratch_release();
    return NULL;
}

static void no_wake(void *user) {
    UNUSED(user);
}

HttpCall *http_start(const HttpRequest *req, void (*wake)(void *user), void *user) {
    HttpCall *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->wake = wake ? wake : no_wake;
    c->user = user;
    c->wake_r = c->wake_w = -1;
    c->idle_ms = req->idle_timeout_ms ? req->idle_timeout_ms : DEFAULT_IDLE_MS;
    c->address_ok = req->address_ok;
    http_parser_init(&c->parser, req->body_limit, NULL, NULL);
    pthread_mutex_init(&c->mutex, NULL);
    bool ok = http_parse_url(req->url, &c->url);
    if (req->unix_socket && req->unix_socket[0]) {
        // A path that does not fit an address is refused, not cut.
        ok = ok && !c->url.https && strlen(req->unix_socket) < sizeof c->unix_socket;
        if (ok) snprintf(c->unix_socket, sizeof c->unix_socket, "%s", req->unix_socket);
    }
    c->curl = ok && !c->unix_socket[0] && (c->url.https || req->via_curl);
    if (ok && c->curl) {
        ok = http_build_curl_config(req, &c->payload);
        array_append(&c->body, (const u8 *)req->body.ptr, req->body.len);
    } else if (ok) {
        ok = http_build_request(req, &c->url, &c->payload);
    }
    int fds[2];
    if (ok && pipe(fds) == 0) {
        c->wake_r = fds[0];
        c->wake_w = fds[1];
        set_nonblocking(fds[0]);
        set_nonblocking(fds[1]);
        c->started = pthread_create(&c->thread, NULL, call_thread, c) == 0;
    }
    if (!c->started) {
        c->bad = true;
        snprintf(c->error, sizeof c->error, "%s", ok ? "cannot start the request" : "bad request");
    }
    return c;
}

static void stop_thread(HttpCall *c) {
    atomic_store(&c->cancel, true);
    char z = 0;
    while (c->wake_w >= 0 && write(c->wake_w, &z, 1) < 0 && errno == EINTR) {
    }
}

bool http_poll(HttpCall *c, HttpBodyFn on_body, void *user) {
    if (c->over) return false;
    if (c->bad) {
        c->over = true;
        return false;
    }
    char io_error[256];
    array_clear(&c->taken);
    pthread_mutex_lock(&c->mutex);
    array_append(&c->taken, c->in.items, c->in.len);
    array_clear(&c->in);
    bool eof = c->eof;
    memcpy(io_error, c->io_error, sizeof io_error);
    pthread_mutex_unlock(&c->mutex);

    c->parser.on_body = on_body;
    c->parser.user = user;
    bool fine = http_parser_feed(&c->parser, (Str){(const char *)c->taken.items, c->taken.len});
    c->parser.on_body = NULL;
    if (!fine) {
        snprintf(c->error, sizeof c->error, "%s", c->parser.error);
        c->over = true;
    } else if (c->parser.state == HTTP_DONE) {
        c->over = true;
    } else if (eof) {
        c->over = true;
        if (io_error[0])
            snprintf(c->error, sizeof c->error, "%s", io_error);
        else if (!http_parser_finish(&c->parser))
            snprintf(c->error, sizeof c->error, "%s", c->parser.error);
    }
    // With the whole response in hand there is nothing left to wait for.
    if (c->over) stop_thread(c);
    return !c->over;
}

int http_status(const HttpCall *c) {
    return c->parser.status;
}

const char *http_error(const HttpCall *c) {
    return c->error[0] ? c->error : NULL;
}

bool http_header(const HttpCall *c, const char *name, Str *value) {
    return http_parser_header(&c->parser, name, value);
}

Str http_head(const HttpCall *c) {
    if (!c->parser.status) return S("");
    return (Str){(const char *)c->parser.head.items, c->parser.head.len};
}

void http_free(HttpCall *c) {
    if (!c) return;
    if (c->started) {
        stop_thread(c);
        pthread_join(c->thread, NULL);
    }
    if (c->wake_r >= 0) close(c->wake_r);
    if (c->wake_w >= 0) close(c->wake_w);
    pthread_mutex_destroy(&c->mutex);
    http_parser_free(&c->parser);
    array_free(&c->payload);
    array_free(&c->body);
    array_free(&c->in);
    array_free(&c->taken);
    free(c);
}
