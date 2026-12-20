// The server of the scripted hosting services: see fake_serve.h.
#include "fake_serve.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static const char *g_log_path;
static int g_port;
static FakeHandler g_handle;

int fake_port(void) {
    return g_port;
}

static bool send_all(int fd, const void *data, usize len) {
    const u8 *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= (usize)n;
    }
    return true;
}

void fake_reply(int fd, int status, const char *type, Str body, const char *extra) {
    char head[640];
    snprintf(head, sizeof head,
             "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%sConnection: close\r\n"
             "\r\n",
             status,
             status < 300   ? "OK"
             : status < 400 ? "Found"
                            : "Error",
             type, body.len, extra ? extra : "");
    send_all(fd, head, strlen(head));
    send_all(fd, body.ptr, body.len);
}

void fake_reply_json(int fd, int status, ByteBuf *b) {
    fake_reply(fd, status, "application/json; charset=utf-8", (Str){(const char *)b->items, b->len},
               NULL);
}

void fake_reply_message(int fd, int status, const char *message) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    fake_key_str(&w, "message", message);
    json_end_object(&w);
    fake_reply_json(fd, status, &b);
    array_free(&b);
}

void fake_key_str(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    if (value)
        json_write_str(w, str_from_cstr(value));
    else
        json_write_null(w);
}

void fake_key_int(JsonWriter *w, const char *key, long long value) {
    json_key(w, key);
    json_write_int(w, value);
}

Str fake_query_str(Str path, const char *name) {
    usize q = str_find_char(path, '?');
    if (q == STR_NPOS) return S("");
    char pattern[64];
    snprintf(pattern, sizeof pattern, "%s=", name);
    Str rest = str_sub(path, q, path.len);
    for (usize at = 1; at < rest.len;) {
        Str part = str_sub(rest, at, rest.len);
        usize amp = str_find_char(part, '&');
        if (amp != STR_NPOS) part = str_sub(part, 0, amp);
        if (str_starts_with(part, str_from_cstr(pattern)))
            return str_sub(part, strlen(pattern), part.len);
        at += part.len + 1;
    }
    return S("");
}

long long fake_query_int(Str path, const char *name, long long fallback) {
    Str v = fake_query_str(path, name);
    Str rest;
    long long n = fake_leading_number(v, &rest);
    return n < 0 ? fallback : n;
}

long long fake_leading_number(Str s, Str *rest) {
    long long n = 0;
    usize i = 0;
    while (i < s.len && i < 15 && s.ptr[i] >= '0' && s.ptr[i] <= '9')
        n = n * 10 + (s.ptr[i++] - '0');
    *rest = str_sub(s, i, s.len);
    return i ? n : -1;
}

char *fake_strdup(Str s) {
    char *p = malloc(s.len + 1);
    if (!p) abort();
    memcpy(p, s.ptr, s.len);
    p[s.len] = 0;
    return p;
}

static Str header(Str head, const char *name) {
    usize n = strlen(name);
    for (usize pos = 0; pos < head.len;) {
        usize nl = str_find_char(str_sub(head, pos, head.len), '\n');
        usize end = nl == STR_NPOS ? head.len : pos + nl;
        Str line = str_sub(head, pos, end);
        pos = end + 1;
        if (line.len <= n || line.ptr[n] != ':') continue;
        bool same = true;
        for (usize i = 0; i < n && same; i++) {
            char c = line.ptr[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            same = c == name[i];
        }
        if (same) return str_trim(str_sub(line, n + 1, line.len));
    }
    return S("");
}

static void record(Str method, Str path, bool auth, Str body) {
    if (!g_log_path) return;
    FILE *f = fopen(g_log_path, "a");
    if (!f) return;
    fprintf(f, "%.*s %.*s auth=%s ", STR_ARG(method), STR_ARG(path), auth ? "yes" : "no");
    for (usize i = 0; i < body.len; i++) fputc((u8)body.ptr[i] < ' ' ? ' ' : body.ptr[i], f);
    fputc('\n', f);
    fclose(f);
}

static void *serve(void *arg) {
    int fd = (int)(intptr_t)arg;
    ByteBuf in = {0};
    usize head_end = 0, length = 0;
    char buf[65536];
    for (;;) {
        if (!head_end) {
            for (usize i = 3; i < in.len && !head_end; i++)
                if (!memcmp(in.items + i - 3, "\r\n\r\n", 4)) head_end = i + 1;
            if (head_end) {
                Str cl = header((Str){(const char *)in.items, head_end}, "content-length");
                for (usize k = 0; k < cl.len && cl.ptr[k] >= '0' && cl.ptr[k] <= '9'; k++)
                    length = length * 10 + (usize)(cl.ptr[k] - '0');
            }
        }
        if (head_end && in.len >= head_end + length) break;
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n <= 0 || in.len > MB(16)) goto out;
        array_append(&in, (const u8 *)buf, (usize)n);
    }
    {
        Str head = {(const char *)in.items, head_end};
        Str body = {(const char *)in.items + head_end, length};
        usize sp = str_find_char(head, ' ');
        Str method = str_sub(head, 0, sp), rest = str_sub(head, sp + 1, head.len);
        Str auth = header(head, "authorization");
        Arena *arena = arena_new(0);
        FakeRequest r = {
            .fd = fd,
            .method = method,
            .path = str_sub(rest, 0, MIN(str_find_char(rest, ' '), rest.len)),
            .body = body,
            .token = str_starts_with(auth, S("Bearer ")) ? str_sub(auth, 7, auth.len) : S(""),
            .json = body.len ? json_parse(arena, body, NULL) : NULL,
            .arena = arena,
        };
        pthread_mutex_lock(&g_mutex);
        record(method, r.path, auth.len != 0, body);
        g_handle(&r);
        pthread_mutex_unlock(&g_mutex);
        arena_free(arena);
    }
out:
    array_free(&in);
    shutdown(fd, SHUT_WR);
    close(fd);
    scratch_release();
    return NULL;
}

static void *watch_stdin(void *arg) {
    UNUSED(arg);
    char c;
    while (read(0, &c, 1) > 0) {
    }
    _exit(0);
}

int fake_serve(int argc, char **argv, const char *name, FakeHandler handle) {
    const char *port_file = NULL;
    bool stay = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port-file") && i + 1 < argc)
            port_file = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc)
            g_log_path = argv[++i];
        else if (!strcmp(argv[i], "--stay"))
            stay = true;
    }
    g_handle = handle;
    signal(SIGPIPE, SIG_IGN);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(s, 64) != 0 ||
        getsockname(s, (struct sockaddr *)&addr, &len) != 0) {
        perror(name);
        return 1;
    }
    g_port = ntohs(addr.sin_port);
    printf("PORT %d\n", g_port);
    fflush(stdout);
    if (port_file) {
        FILE *f = fopen(port_file, "w");
        if (f) {
            fprintf(f, "%d\n", g_port);
            fclose(f);
        }
    }
    pthread_t t;
    if (!stay) pthread_create(&t, NULL, watch_stdin, NULL);
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd < 0) continue;
        pthread_t worker;
        if (pthread_create(&worker, NULL, serve, (void *)(intptr_t)fd) == 0)
            pthread_detach(worker);
        else
            close(fd);
    }
}
