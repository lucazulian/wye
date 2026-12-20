// A scripted kubectl, for the tests and `make smoke-kube`; run as `kubectl` (a link named so).
// The scenario is the JSON file named by FAKE_KUBE_SCENARIO:
//
//   {"contexts": [{"name": "kind-dev", "cluster": "kind-dev", "user": "kind-dev",
//                  "namespace": "default"}],
//    "current": "kind-dev",
//    "version": "v1.31.2",
//    "objects": [{"kind": "Deployment", "metadata": {...}, "spec": {...}, "status": {...}}],
//    "forbidden": ["Node"],               kinds whose list answers 403
//    "proxy_error": "...",                kubectl proxy writes it on stderr and ends with 1
//    "watch": [{"after_ms": 500, "type": "MODIFIED", "object": {...}}],
//    "gone_once": ["Pod"],                the first watch of these kinds answers ERROR 410
//    "logs": ["line", ...]}
//
//   kubectl config view -o json         the contexts, as kubectl prints them
//   kubectl proxy --unix-socket=PATH --context=NAME [--reject-methods=...]
//                                       an API server on PATH: "Starting to serve on PATH" on
//                                       stdout once listening; ends when stdin reaches its end,
//                                       or on SIGTERM. An unknown context is an error, as in
//                                       kubectl
//   kubectl logs ...                    the scenario's lines; with -f it then waits
//   kubectl describe|get ...            "fake kubectl describe ..." and the arguments
//   kubectl anything else               "fake kubectl: ..." and the arguments
//
// The server answers GET /version and the list of every kind (/api/v1/pods,
// /apis/apps/v1/deployments...) with the scenario's objects of that kind, each given a
// resourceVersion. ?watch=1 opens a chunked stream: the scheduled events of that kind newer than
// resourceVersion=, as they fall due, then the end after timeoutSeconds=. Any method but GET
// answers 403, as kubectl proxy with --reject-methods does. FAKE_KUBE_VERBOSE: every request
// line on stderr.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"
#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_CONNS 128
#define MAX_HEAD KB(64)

typedef struct Kind {
    const char *name, *path;
} Kind;

// Written out here rather than taken from kube/model, so that a wrong path there fails a test.
static const Kind k_kinds[] = {
    {"Namespace", "/api/v1/namespaces"},
    {"Node", "/api/v1/nodes"},
    {"Pod", "/api/v1/pods"},
    {"Deployment", "/apis/apps/v1/deployments"},
    {"StatefulSet", "/apis/apps/v1/statefulsets"},
    {"DaemonSet", "/apis/apps/v1/daemonsets"},
    {"ReplicaSet", "/apis/apps/v1/replicasets"},
    {"Job", "/apis/batch/v1/jobs"},
    {"CronJob", "/apis/batch/v1/cronjobs"},
    {"Service", "/api/v1/services"},
    {"Ingress", "/apis/networking.k8s.io/v1/ingresses"},
    {"Event", "/api/v1/events"},
};

typedef struct Scheduled {
    u64 after_ms;
    u64 rv; // given when it falls due
    Str kind, type;
    const JsonValue *object;
} Scheduled;

typedef struct Conn {
    int fd;
    ByteBuf in, out;
    bool close_after;
    i32 watch_kind; // -1: not a watch
    u64 watch_from; // events newer than this resourceVersion
    u64 watch_until_ns;
} Conn;

static Arena *g_arena;
static JsonValue *g_scenario;
static Array(Scheduled) g_watch;
static bool g_gone_used[ARRAY_LEN(k_kinds)];
static Conn *g_conns[MAX_CONNS];
static u64 g_start_ns, g_rv = 100;
static volatile sig_atomic_t g_quit;

static void put(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static void putf(ByteBuf *b, const char *fmt, ...) WYE_PRINTF(2, 3);
static void putf(ByteBuf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) put(b, (Str){tmp, (usize)MIN((usize)n, sizeof tmp - 1)});
}

static bool load_scenario(void) {
    const char *path = getenv("FAKE_KUBE_SCENARIO");
    Str text;
    if (!path || !os_read_file(g_arena, path, &text)) {
        fprintf(stderr, "fake kubectl: FAKE_KUBE_SCENARIO names no readable file\n");
        return false;
    }
    Str error = {0};
    g_scenario = json_parse(g_arena, text, &error);
    if (!g_scenario) {
        fprintf(stderr, "fake kubectl: the scenario: %.*s\n", STR_ARG(error));
        return false;
    }
    return true;
}

static bool in_list(const char *key, Str value) {
    const JsonValue *list = json_get(g_scenario, key);
    for (u32 i = 0; list && i < list->item_count; i++)
        if (str_eq(json_str(list->items[i], S("")), value)) return true;
    return false;
}

static bool known_context(Str name) {
    const JsonValue *list = json_get(g_scenario, "contexts");
    for (u32 i = 0; list && i < list->item_count; i++)
        if (str_eq(json_str(json_get(list->items[i], "name"), S("")), name)) return true;
    return false;
}

// --- kubectl config view ------------------------------------------------------------------

static int config_view(void) {
    ByteBuf b = {0};
    JsonWriter w = json_writer_pretty(&b, 4);
    json_begin_object(&w);
    json_key(&w, "kind");
    json_write_str(&w, S("Config"));
    json_key(&w, "clusters");
    json_begin_array(&w);
    const JsonValue *list = json_get(g_scenario, "contexts");
    for (u32 i = 0; list && i < list->item_count; i++) {
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, json_str(json_get(list->items[i], "cluster"), S("")));
        json_key(&w, "cluster");
        json_begin_object(&w);
        json_key(&w, "server");
        json_write_str(&w, S("https://127.0.0.1:6443"));
        json_key(&w, "certificate-authority-data");
        json_write_str(&w, S("DATA+OMITTED"));
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "contexts");
    json_begin_array(&w);
    for (u32 i = 0; list && i < list->item_count; i++) {
        const JsonValue *c = list->items[i];
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, json_str(json_get(c, "name"), S("")));
        json_key(&w, "context");
        json_begin_object(&w);
        static const char *const k_fields[] = {"cluster", "user", "namespace"};
        for (u32 k = 0; k < ARRAY_LEN(k_fields); k++) {
            Str v = json_str(json_get(c, k_fields[k]), S(""));
            if (!v.len) continue;
            json_key(&w, k_fields[k]);
            json_write_str(&w, v);
        }
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "current-context");
    json_write_str(&w, json_str(json_get(g_scenario, "current"), S("")));
    json_key(&w, "users");
    json_begin_array(&w);
    json_end_array(&w);
    json_end_object(&w);
    fwrite(b.items, 1, b.len, stdout);
    putchar('\n');
    array_free(&b);
    return 0;
}

// --- the API server -----------------------------------------------------------------------

static i32 kind_of_path(Str path) {
    for (u32 i = 0; i < ARRAY_LEN(k_kinds); i++)
        if (str_eq(path, str_from_cstr(k_kinds[i].path))) return (i32)i;
    return -1;
}

static void reply(Conn *c, int status, Str body) {
    const char *reason = status == 200   ? "OK"
                         : status == 403 ? "Forbidden"
                         : status == 404 ? "Not Found"
                                         : "Error";
    putf(&c->out, "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n",
         status, reason, body.len);
    put(&c->out, body);
}

static void reply_status(Conn *c, int code, const char *message) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "kind");
    json_write_str(&w, S("Status"));
    json_key(&w, "status");
    json_write_str(&w, S("Failure"));
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    json_key(&w, "code");
    json_write_int(&w, code);
    json_end_object(&w);
    reply(c, code, (Str){(const char *)b.items, b.len});
    array_free(&b);
}

// An object as the API gives it: its metadata with a resourceVersion.
static void write_object(JsonWriter *w, const JsonValue *o, u64 rv) {
    json_begin_object(w);
    for (u32 i = 0; i < o->member_count; i++) {
        const JsonMember *m = &o->members[i];
        json_key(w, str_cstr(g_arena, m->key));
        if (!str_eq(m->key, S("metadata"))) {
            json_write_value(w, m->value);
            continue;
        }
        json_begin_object(w);
        for (u32 k = 0; k < m->value->member_count; k++) {
            json_key(w, str_cstr(g_arena, m->value->members[k].key));
            json_write_value(w, m->value->members[k].value);
        }
        char text[32];
        snprintf(text, sizeof text, "%llu", (unsigned long long)rv);
        json_key(w, "resourceVersion");
        json_write_str(w, str_from_cstr(text));
        json_end_object(w);
    }
    json_end_object(w);
}

static void serve_list(Conn *c, i32 kind) {
    if (in_list("forbidden", str_from_cstr(k_kinds[kind].name))) {
        char message[256];
        snprintf(message, sizeof message,
                 "%ss is forbidden: User \"dev\" cannot list resource in the cluster scope",
                 k_kinds[kind].name);
        reply_status(c, 403, message);
        return;
    }
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "kind");
    json_write_str(&w, str_fmt(g_arena, "%sList", k_kinds[kind].name));
    json_key(&w, "metadata");
    json_begin_object(&w);
    char text[32];
    snprintf(text, sizeof text, "%llu", (unsigned long long)g_rv);
    json_key(&w, "resourceVersion");
    json_write_str(&w, str_from_cstr(text));
    json_end_object(&w);
    json_key(&w, "items");
    json_begin_array(&w);
    const JsonValue *objects = json_get(g_scenario, "objects");
    for (u32 i = 0; objects && i < objects->item_count; i++) {
        const JsonValue *o = objects->items[i];
        if (str_eq(json_str(json_get(o, "kind"), S("")), str_from_cstr(k_kinds[kind].name)))
            write_object(&w, o, 1 + i);
    }
    json_end_array(&w);
    json_end_object(&w);
    reply(c, 200, (Str){(const char *)b.items, b.len});
    array_free(&b);
}

static Str query_value(Str query, const char *name) {
    Str key = str_fmt(g_arena, "%s=", name);
    while (query.len) {
        usize amp = str_find_char(query, '&');
        Str part = amp == STR_NPOS ? query : str_sub(query, 0, amp);
        if (str_starts_with(part, key)) return str_sub(part, key.len, part.len);
        query = amp == STR_NPOS ? S("") : str_sub(query, amp + 1, query.len);
    }
    return S("");
}

static void send_chunk(Conn *c, Str line) {
    putf(&c->out, "%zx\r\n", line.len + 1);
    put(&c->out, line);
    put(&c->out, S("\n\r\n"));
}

static void open_watch(Conn *c, i32 kind, Str query) {
    putf(&c->out, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                  "Transfer-Encoding: chunked\r\n\r\n");
    c->watch_kind = kind;
    c->watch_from = strtoull(str_cstr(g_arena, query_value(query, "resourceVersion")), NULL, 10);
    u64 seconds = strtoull(str_cstr(g_arena, query_value(query, "timeoutSeconds")), NULL, 10);
    c->watch_until_ns = seconds ? os_now_ns() + seconds * 1000000000ull : 0;
    if (in_list("gone_once", str_from_cstr(k_kinds[kind].name)) && !g_gone_used[kind]) {
        g_gone_used[kind] = true;
        send_chunk(c, S("{\"type\":\"ERROR\",\"object\":{\"kind\":\"Status\",\"code\":410,"
                        "\"message\":\"too old resource version\"}}"));
        put(&c->out, S("0\r\n\r\n"));
        c->close_after = true;
    }
}

static void handle(Conn *c, Str method, Str target) {
    if (getenv("FAKE_KUBE_VERBOSE"))
        fprintf(stderr, "fake kubectl: %.*s %.*s\n", STR_ARG(method), STR_ARG(target));
    if (!str_eq(method, S("GET"))) {
        reply(c, 403, S("Forbidden\n"));
        return;
    }
    usize q = str_find_char(target, '?');
    Str path = q == STR_NPOS ? target : str_sub(target, 0, q);
    Str query = q == STR_NPOS ? S("") : str_sub(target, q + 1, target.len);
    if (str_eq(path, S("/version"))) {
        Str v = json_str(json_get(g_scenario, "version"), S("v1.31.2"));
        reply(c, 200,
              str_fmt(g_arena, "{\"major\":\"1\",\"minor\":\"31\",\"gitVersion\":\"%.*s\"}",
                      STR_ARG(v)));
        return;
    }
    i32 kind = kind_of_path(path);
    if (kind < 0) {
        reply_status(c, 404, "the server could not find the requested resource");
        return;
    }
    if (str_eq(query_value(query, "watch"), S("1")))
        open_watch(c, kind, query);
    else
        serve_list(c, kind);
}

static void close_conn(int i) {
    Conn *c = g_conns[i];
    if (!c) return;
    close(c->fd);
    array_free(&c->in);
    array_free(&c->out);
    free(c);
    g_conns[i] = NULL;
}

static bool take_requests(Conn *c) {
    while (c->watch_kind < 0 && !c->close_after) {
        Str in = {(const char *)c->in.items, c->in.len};
        usize end = str_find(in, S("\r\n\r\n"));
        if (end == STR_NPOS) return in.len < MAX_HEAD;
        Str head = str_sub(in, 0, end);
        usize line_end = str_find(head, S("\r\n"));
        Str request = line_end == STR_NPOS ? head : str_sub(head, 0, line_end);
        usize sp1 = str_find_char(request, ' ');
        Str method = sp1 == STR_NPOS ? request : str_sub(request, 0, sp1);
        Str after = sp1 == STR_NPOS ? S("") : str_sub(request, sp1 + 1, request.len);
        usize sp2 = str_find_char(after, ' ');
        Str target = sp2 == STR_NPOS ? after : str_sub(after, 0, sp2);
        ArenaMark mark = arena_mark(g_arena);
        handle(c, method, target);
        arena_reset_to(mark);
        usize used = end + 4;
        memmove(c->in.items, c->in.items + used, c->in.len - used);
        c->in.len -= used;
    }
    return true;
}

// Scheduled events that fall due get their resourceVersion, and go to the watches of their kind.
static void fire_watch(void) {
    u64 elapsed_ms = (os_now_ns() - g_start_ns) / 1000000;
    for (usize i = 0; i < g_watch.len; i++) {
        Scheduled *s = &g_watch.items[i];
        if (!s->rv && elapsed_ms >= s->after_ms) s->rv = ++g_rv;
    }
    for (int k = 0; k < MAX_CONNS; k++) {
        Conn *c = g_conns[k];
        if (!c || c->watch_kind < 0 || c->close_after) continue;
        for (usize i = 0; i < g_watch.len; i++) {
            Scheduled *s = &g_watch.items[i];
            if (!s->rv || s->rv <= c->watch_from ||
                !str_eq(s->kind, str_from_cstr(k_kinds[c->watch_kind].name)))
                continue;
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            json_begin_object(&w);
            json_key(&w, "type");
            json_write_str(&w, s->type);
            json_key(&w, "object");
            write_object(&w, s->object, s->rv);
            json_end_object(&w);
            send_chunk(c, (Str){(const char *)b.items, b.len});
            array_free(&b);
            c->watch_from = s->rv;
        }
        if (c->watch_until_ns && os_now_ns() >= c->watch_until_ns) {
            put(&c->out, S("0\r\n\r\n"));
            c->close_after = true;
        }
    }
}

static void on_signal(int sig) {
    UNUSED(sig);
    g_quit = 1;
}

static int proxy(int argc, char **argv) {
    const char *socket_path = NULL, *context = "";
    for (int i = 2; i < argc; i++) {
        if (!strncmp(argv[i], "--unix-socket=", 14)) socket_path = argv[i] + 14;
        if (!strncmp(argv[i], "--context=", 10)) context = argv[i] + 10;
    }
    Str error = json_str(json_get(g_scenario, "proxy_error"), S(""));
    if (error.len) {
        fprintf(stderr, "%.*s\n", STR_ARG(error));
        return 1;
    }
    if (!known_context(str_from_cstr(context))) {
        fprintf(stderr, "error: context \"%s\" does not exist\n", context);
        return 1;
    }
    if (!socket_path) {
        fprintf(stderr, "fake kubectl: proxy needs --unix-socket\n");
        return 1;
    }
    const JsonValue *watch = json_get(g_scenario, "watch");
    for (u32 i = 0; watch && i < watch->item_count; i++) {
        const JsonValue *v = watch->items[i];
        const JsonValue *object = json_get(v, "object");
        Scheduled s = {.after_ms = (u64)json_int(json_get(v, "after_ms"), 0),
                       .kind = json_str(json_get(object, "kind"), S("")),
                       .type = json_str(json_get(v, "type"), S("MODIFIED")),
                       .object = object};
        if (object) array_push(&g_watch, s);
    }
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    if (strlen(socket_path) >= sizeof addr.sun_path) return 1;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socket_path);
    unlink(socket_path);
    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (lfd < 0 || bind(lfd, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(lfd, 64) != 0) {
        fprintf(stderr, "error: listen unix %s: %s\n", socket_path, strerror(errno));
        return 1;
    }
    fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL) | O_NONBLOCK);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    g_start_ns = os_now_ns();
    printf("Starting to serve on %s\n", socket_path);
    fflush(stdout);
    struct stat st;
    bool watch_stdin = fstat(0, &st) == 0 && S_ISFIFO(st.st_mode);
    while (!g_quit) {
        struct pollfd fds[MAX_CONNS + 2];
        int map[MAX_CONNS + 2];
        nfds_t n = 0;
        fds[n] = (struct pollfd){lfd, POLLIN, 0};
        map[n++] = -1;
        if (watch_stdin) {
            fds[n] = (struct pollfd){0, POLLIN, 0};
            map[n++] = -2;
        }
        for (int i = 0; i < MAX_CONNS; i++) {
            if (!g_conns[i]) continue;
            fds[n] = (struct pollfd){g_conns[i]->fd,
                                     (short)(POLLIN | (g_conns[i]->out.len ? POLLOUT : 0)), 0};
            map[n++] = i;
        }
        int ready = poll(fds, n, 10);
        if (ready < 0 && errno != EINTR) break;
        for (nfds_t k = 0; ready > 0 && k < n; k++) {
            if (!fds[k].revents) continue;
            if (map[k] == -1) {
                int fd;
                while ((fd = accept(lfd, NULL, NULL)) >= 0) {
                    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
                    int slot = -1;
                    for (int i = 0; i < MAX_CONNS && slot < 0; i++)
                        if (!g_conns[i]) slot = i;
                    if (slot < 0) {
                        close(fd);
                        continue;
                    }
                    g_conns[slot] = calloc(1, sizeof(Conn));
                    g_conns[slot]->fd = fd;
                    g_conns[slot]->watch_kind = -1;
                }
            } else if (map[k] == -2) {
                char tmp[256];
                ssize_t got = read(0, tmp, sizeof tmp);
                if (got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN)) g_quit = 1;
            } else {
                Conn *c = g_conns[map[k]];
                if (!c || !(fds[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
                u8 tmp[16384];
                ssize_t got = read(c->fd, tmp, sizeof tmp);
                if (got > 0 && c->in.len < MAX_HEAD)
                    array_append(&c->in, tmp, (usize)got);
                else if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR))
                    close_conn(map[k]);
            }
        }
        fire_watch();
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = g_conns[i];
            if (!c) continue;
            if (!take_requests(c)) {
                close_conn(i);
                continue;
            }
            while (c->out.len) {
                ssize_t sent = write(c->fd, c->out.items, c->out.len);
                if (sent <= 0) {
                    if (sent < 0 && (errno == EAGAIN || errno == EINTR)) break;
                    c->close_after = true;
                    array_clear(&c->out);
                    break;
                }
                memmove(c->out.items, c->out.items + sent, c->out.len - (usize)sent);
                c->out.len -= (usize)sent;
            }
            if (c->close_after && !c->out.len) close_conn(i);
        }
    }
    for (int i = 0; i < MAX_CONNS; i++) close_conn(i);
    close(lfd);
    unlink(socket_path);
    array_free(&g_watch);
    return 0;
}

// --- the rest of the command line ----------------------------------------------------------

static int logs(int argc, char **argv) {
    bool follow = false;
    for (int i = 2; i < argc; i++)
        if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--follow")) follow = true;
    const JsonValue *lines = json_get(g_scenario, "logs");
    for (u32 i = 0; lines && i < lines->item_count; i++)
        printf("%.*s\n", STR_ARG(json_str(lines->items[i], S(""))));
    fflush(stdout);
    while (follow) sleep(60);
    return 0;
}

int main(int argc, char **argv) {
    g_arena = arena_new(MB(1));
    if (!load_scenario()) return 1;
    int status;
    if (argc >= 3 && !strcmp(argv[1], "config") && !strcmp(argv[2], "view")) {
        status = config_view();
    } else if (argc >= 2 && !strcmp(argv[1], "proxy")) {
        status = proxy(argc, argv);
    } else if (argc >= 2 && !strcmp(argv[1], "logs")) {
        status = logs(argc, argv);
    } else {
        bool named = argc >= 2 && (!strcmp(argv[1], "describe") || !strcmp(argv[1], "get"));
        fputs(named ? "fake kubectl" : "fake kubectl:", stdout);
        for (int i = 1; i < argc; i++) printf(" %s", argv[i]);
        printf("\n");
        status = 0;
    }
    arena_free(g_arena);
    return status;
}
