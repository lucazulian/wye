#include "kube/engine.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"
#include "net/http.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MS (1000000ull)
#define WATCH_LINE_MAX MB(8)     // one event: a whole object
#define CONFIG_MAX MB(4)         // what kubectl config view prints
#define CONNECT_TIMEOUT_MS 30000 // for the proxy to say it serves, and for /version
#define READY_LINE "Starting to serve on "

typedef struct KindState {
    char error[256]; // why it is empty
    bool listed;     // listed, or refused, since the cluster answered
    bool list_wanted;
    u64 list_due_ns;
    HttpCall *list;
    ByteBuf list_body;
    HttpCall *watch;
    bool watch_open; // a 200 came back on it
    ByteBuf line;
    bool skip;        // a line too long: dropped up to its end
    bool relist;      // the watch said 410: list again once it ends
    char version[64]; // the resourceVersion to watch from
    u64 watch_due_ns;
    u32 watch_retry_ms;
} KindState;

struct KubeEngine {
    char kubectl[1024];
    char context_wanted[256];
    char context[256];
    char dir[64];     // the private folder: the proxy's socket and the logs
    char socket[128]; // short: a Unix socket's path is at most 104 bytes on macOS
    u32 retry_min_ms, retry_max_ms, watch_seconds;
    void (*wake)(void *user);
    void *user;

    KubeEngineState state;
    char error[512];
    Arena *config_arena;
    KubeConfig config;
    bool has_config;

    Process *child; // kubectl config view, then kubectl proxy
    ByteBuf child_out;
    HttpCall *version;
    ByteBuf version_body;
    char server_version[64];
    u64 connect_deadline_ns;
    u64 retry_ns;
    u32 retry_ms;

    KindState kinds[KUBE_KIND_COUNT];
    KubeCluster cluster;
    u64 requests;
    bool changed;
};

static void no_wake(void *user) {
    UNUSED(user);
}

static void log_path(const KubeEngine *e, const char *name, char *out, usize cap) {
    snprintf(out, cap, "%s/%s.log", e->dir, name);
}

// The end of what kubectl wrote on stderr: its last line that says something.
static void child_message(const KubeEngine *e, const char *name, char *out, usize cap) {
    char path[128];
    log_path(e, name, path, sizeof path);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = {0};
    out[0] = 0;
    if (os_read_file(scratch.arena, path, &text)) {
        text = str_trim(text);
        usize nl = text.len;
        while (nl > 0 && text.ptr[nl - 1] != '\n') nl--;
        Str last = kube_clean(scratch.arena, str_sub(text, nl, text.len), 300);
        snprintf(out, cap, "%.*s", STR_ARG(last));
    }
    scratch_end(scratch);
}

static void stop_kind(KindState *k) {
    http_free(k->list);
    k->list = NULL;
    array_clear(&k->list_body);
    http_free(k->watch);
    k->watch = NULL;
    k->watch_open = false;
    array_clear(&k->line);
    k->skip = false;
    k->relist = false;
}

static void stop_child(KubeEngine *e) {
    if (e->child) process_stop(e->child, 1000);
    e->child = NULL;
    array_clear(&e->child_out);
}

static void stop_all(KubeEngine *e) {
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) stop_kind(&e->kinds[k]);
    http_free(e->version);
    e->version = NULL;
    array_clear(&e->version_body);
    stop_child(e);
    char path[192];
    snprintf(path, sizeof path, "%s", e->socket);
    os_remove_file(path);
}

static void fail_at(KubeEngine *e, const char *message, u64 now_ns) {
    stop_all(e);
    e->state = KUBE_FAILED;
    snprintf(e->error, sizeof e->error, "%s", message);
    e->retry_ns = now_ns + (u64)e->retry_ms * MS;
    e->retry_ms = MIN(e->retry_ms * 2, e->retry_max_ms);
    e->changed = true;
}

static Process *start_kubectl(KubeEngine *e, char *const *args, const char *log_name, u64 now_ns) {
    char log[128];
    log_path(e, log_name, log, sizeof log);
    char *argv[16];
    u32 n = 0;
    argv[n++] = e->kubectl;
    for (u32 i = 0; args[i] && n < ARRAY_LEN(argv) - 1; i++) argv[n++] = args[i];
    argv[n] = NULL;
    Process *p = process_start(argv, NULL, log, e->wake, e->user);
    if (!p) {
        char message[1200];
        snprintf(message, sizeof message,
                 "kubectl could not be started (%s): install it, or name it in "
                 "\"kubernetes\": {\"kubectl\": \"/path/to/kubectl\"}",
                 e->kubectl);
        fail_at(e, message, now_ns);
        return NULL;
    }
    os_child_named(process_pid(p), "kubectl");
    return p;
}

static void start_config(KubeEngine *e, u64 now_ns) {
    e->state = KUBE_CONFIG;
    e->error[0] = 0;
    char *args[] = {"config", "view", "-o", "json", NULL};
    e->child = start_kubectl(e, args, "config", now_ns);
    e->changed = true;
}

static void start_proxy(KubeEngine *e, u64 now_ns) {
    e->state = KUBE_CONNECTING;
    os_remove_file(e->socket);
    char socket_arg[192], context_arg[300];
    snprintf(socket_arg, sizeof socket_arg, "--unix-socket=%s", e->socket);
    snprintf(context_arg, sizeof context_arg, "--context=%s", e->context);
    char *args[] = {"proxy", socket_arg, context_arg, "--reject-methods=POST,PUT,PATCH,DELETE",
                    NULL};
    e->child = start_kubectl(e, args, "proxy", now_ns);
    e->connect_deadline_ns = now_ns + (u64)CONNECT_TIMEOUT_MS * MS;
    e->changed = true;
}

static HttpCall *start_get(KubeEngine *e, const char *path, u32 idle_ms) {
    char url[1024];
    snprintf(url, sizeof url, "http://kubernetes%s", path);
    HttpRequest req = {
        .method = "GET",
        .url = str_from_cstr(url),
        .idle_timeout_ms = idle_ms,
        .unix_socket = e->socket,
    };
    e->requests++;
    return http_start(&req, e->wake, e->user);
}

KubeEngine *kube_engine_new(const KubeEngineOptions *o, void (*wake)(void *user), void *user) {
    KubeEngine *e = calloc(1, sizeof *e);
    ASSERT(e);
    snprintf(e->kubectl, sizeof e->kubectl, "%s",
             o->kubectl && o->kubectl[0] ? o->kubectl : "kubectl");
    snprintf(e->context_wanted, sizeof e->context_wanted, "%s", o->context ? o->context : "");
    e->retry_min_ms = o->retry_min_ms ? o->retry_min_ms : 1000;
    e->retry_max_ms = MAX(o->retry_max_ms ? o->retry_max_ms : 30000, e->retry_min_ms);
    e->watch_seconds = o->watch_seconds ? o->watch_seconds : 300;
    e->wake = wake ? wake : no_wake;
    e->user = user;
    e->retry_ms = e->retry_min_ms;
    e->config_arena = arena_new(KB(16));
    snprintf(e->dir, sizeof e->dir, "/tmp/wye-kube-XXXXXX");
    u64 now = os_now_ns();
    if (!mkdtemp(e->dir)) {
        e->dir[0] = 0;
        fail_at(e, "no private folder could be made in /tmp for kubectl's socket", now);
        return e;
    }
    snprintf(e->socket, sizeof e->socket, "%s/k.sock", e->dir);
    start_config(e, now);
    return e;
}

void kube_engine_free(KubeEngine *e) {
    if (!e) return;
    // http_free joins each request's thread and process_stop the child's reader, so no wake
    // can come after this.
    stop_all(e);
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        array_free(&e->kinds[k].list_body);
        array_free(&e->kinds[k].line);
    }
    array_free(&e->child_out);
    array_free(&e->version_body);
    kube_cluster_free(&e->cluster);
    arena_free(e->config_arena);
    if (e->dir[0]) {
        char path[128];
        log_path(e, "config", path, sizeof path);
        os_remove_file(path);
        log_path(e, "proxy", path, sizeof path);
        os_remove_file(path);
        rmdir(e->dir);
    }
    free(e);
}

KubeEngineState kube_engine_state(const KubeEngine *e) {
    return e->state;
}

const char *kube_engine_error(const KubeEngine *e) {
    return e->error;
}

const KubeConfig *kube_engine_config(const KubeEngine *e) {
    return e->has_config ? &e->config : NULL;
}

const char *kube_engine_context(const KubeEngine *e) {
    return e->context;
}

const char *kube_engine_server_version(const KubeEngine *e) {
    return e->server_version;
}

KubeCluster *kube_engine_cluster(KubeEngine *e) {
    return &e->cluster;
}

const char *kube_engine_kind_error(const KubeEngine *e, KubeKind kind) {
    return (u32)kind < KUBE_KIND_COUNT ? e->kinds[kind].error : "";
}

bool kube_engine_synced(const KubeEngine *e) {
    if (e->state != KUBE_READY) return false;
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++)
        if (!e->kinds[k].listed) return false;
    return true;
}

u64 kube_engine_requests(const KubeEngine *e) {
    return e->requests;
}

// --- kubectl ----------------------------------------------------------------------------------

// The child's output so far; true once it has ended.
static bool read_child(KubeEngine *e) {
    bool going = channel_receive(process_channel(e->child), &e->child_out);
    if (e->child_out.len > CONFIG_MAX) e->child_out.len = CONFIG_MAX;
    return !going;
}

static void poll_config(KubeEngine *e, u64 now_ns) {
    if (!e->child || !read_child(e)) return;
    int code = process_stop(e->child, 1000);
    e->child = NULL;
    char message[700];
    if (code != 0) {
        char said[400];
        child_message(e, "config", said, sizeof said);
        snprintf(message, sizeof message, "kubectl config view failed%s%s", said[0] ? ": " : "",
                 said);
        array_clear(&e->child_out);
        fail_at(e, message, now_ns);
        return;
    }
    arena_clear(e->config_arena);
    Str why = {0};
    Str json = {(const char *)e->child_out.items, e->child_out.len};
    bool ok = kube_decode_config(e->config_arena, json, &e->config, &why);
    array_clear(&e->child_out);
    if (!ok) {
        snprintf(message, sizeof message, "%.*s", STR_ARG(why));
        fail_at(e, message, now_ns);
        return;
    }
    e->has_config = true;
    Str chosen = e->context_wanted[0] ? str_from_cstr(e->context_wanted) : e->config.current;
    bool known = false;
    for (u32 i = 0; i < e->config.count; i++) known |= str_eq(e->config.contexts[i].name, chosen);
    if (!chosen.len || !known) {
        if (chosen.len)
            snprintf(message, sizeof message, "the context %.*s is not in kubectl's configuration",
                     STR_ARG(chosen));
        else
            snprintf(message, sizeof message,
                     "kubectl's configuration has no current context: choose one");
        fail_at(e, message, now_ns);
        return;
    }
    snprintf(e->context, sizeof e->context, "%.*s", STR_ARG(chosen));
    start_proxy(e, now_ns);
}

static void poll_proxy_start(KubeEngine *e, u64 now_ns) {
    if (!e->child) return;
    bool ended = read_child(e);
    Str out = {(const char *)e->child_out.items, e->child_out.len};
    if (!e->version && str_find(out, S(READY_LINE)) != STR_NPOS) {
        e->version = start_get(e, "/version", CONNECT_TIMEOUT_MS);
        e->changed = true;
    }
    if (ended) {
        char said[400], message[700];
        child_message(e, "proxy", said, sizeof said);
        snprintf(message, sizeof message, "kubectl proxy ended%s%s", said[0] ? ": " : "", said);
        fail_at(e, message, now_ns);
        return;
    }
    if (now_ns >= e->connect_deadline_ns && !e->version) {
        fail_at(e, "kubectl proxy did not start within 30 seconds", now_ns);
    }
}

// --- lists and watches ------------------------------------------------------------------------

static void start_list(KubeEngine *e, KubeKind kind) {
    KindState *k = &e->kinds[kind];
    k->list_wanted = false;
    array_clear(&k->list_body);
    // A list of a large cluster takes a while to come: 60 s of silence is not an answer.
    k->list = start_get(e, kube_kind_path(kind), 60000);
}

// A resourceVersion goes into a query: only what servers put in one.
static bool valid_version(Str v) {
    if (!v.len || v.len >= 64) return false;
    for (usize i = 0; i < v.len; i++) {
        char c = v.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              c == '-' || c == '.' || c == '_'))
            return false;
    }
    return true;
}

static void start_watch(KubeEngine *e, KubeKind kind) {
    KindState *k = &e->kinds[kind];
    char path[512];
    snprintf(path, sizeof path,
             "%s?watch=1&allowWatchBookmarks=true&resourceVersion=%s&timeoutSeconds=%u",
             kube_kind_path(kind), k->version, e->watch_seconds);
    // The server ends the watch itself after watch_seconds; bookmarks come about once a minute.
    k->watch = start_get(e, path, (e->watch_seconds + 90) * 1000);
    k->watch_open = false;
    array_clear(&k->line);
    k->skip = false;
}

static void set_version(KindState *k, Str v) {
    if (!valid_version(v)) return;
    snprintf(k->version, sizeof k->version, "%.*s", STR_ARG(v));
}

static void on_list_body(void *user, Str bytes) {
    KindState *k = user;
    array_append(&k->list_body, (const u8 *)bytes.ptr, bytes.len);
}

static void finish_list(KubeEngine *e, KubeKind kind, u64 now_ns) {
    KindState *k = &e->kinds[kind];
    int status = http_status(k->list);
    const char *err = http_error(k->list);
    http_free(k->list);
    k->list = NULL;
    ArenaMark scratch = scratch_begin(NULL);
    Str body = {(const char *)k->list_body.items, k->list_body.len};
    char message[512];
    if (err && status == 0) {
        snprintf(message, sizeof message, "the cluster did not answer through kubectl proxy: %s",
                 err);
        array_clear(&k->list_body);
        scratch_end(scratch);
        fail_at(e, message, now_ns);
        return;
    }
    e->changed = true;
    if (status == 403 || status == 404) {
        // Not allowed, or not served: this kind stays empty and the others go on.
        Str said = kube_error_message(scratch.arena, body);
        snprintf(k->error, sizeof k->error, "%s",
                 status == 403 ? "no permission to list them" : "not served by this cluster");
        if (status == 403 && said.len)
            snprintf(k->error, sizeof k->error, "no permission: %.*s", STR_ARG(said));
        kube_cluster_replace(&e->cluster, kind, NULL, 0);
        k->listed = true;
    } else {
        KubeList list;
        Str why = {0};
        if (!err && status == 200 && kube_decode_list(scratch.arena, body, kind, &list, &why)) {
            kube_cluster_replace(&e->cluster, kind, list.items, list.count);
            k->error[0] = 0;
            k->listed = true;
            k->version[0] = 0;
            set_version(k, list.resource_version);
            if (k->version[0]) {
                k->watch_retry_ms = e->retry_min_ms;
                start_watch(e, kind);
            } else {
                // No version to watch from: list again now and then.
                k->list_due_ns = now_ns + 30000 * MS;
            }
        } else {
            Str said = err             ? str_from_cstr(err)
                       : status != 200 ? kube_error_message(scratch.arena, body)
                                       : why;
            snprintf(k->error, sizeof k->error, "the list could not be read: %.*s", STR_ARG(said));
            k->list_due_ns = now_ns + (u64)e->retry_ms * MS;
        }
    }
    array_clear(&k->list_body);
    scratch_end(scratch);
}

typedef struct WatchSink {
    KubeEngine *e;
    KubeKind kind;
} WatchSink;

static void apply_watch_line(KubeEngine *e, KubeKind kind, Str line) {
    line = str_trim(line);
    if (!line.len) return;
    KindState *k = &e->kinds[kind];
    ArenaMark scratch = scratch_begin(NULL);
    KubeWatchEvent ev;
    if (kube_decode_watch_event(scratch.arena, line, kind, &ev, NULL)) {
        if (ev.type == KUBE_WATCH_ERROR) {
            // 410: the version is too old. Anything else: start over from a list as well.
            k->relist = true;
        } else {
            set_version(k, ev.object.resource_version);
            kube_cluster_apply(&e->cluster, kind, &ev);
            if (ev.type != KUBE_WATCH_BOOKMARK) e->changed = true;
        }
    }
    scratch_end(scratch);
}

static void on_watch_bytes(void *user, Str bytes) {
    WatchSink *sink = user;
    KindState *k = &sink->e->kinds[sink->kind];
    while (bytes.len) {
        usize nl = str_find_char(bytes, '\n');
        Str part = nl == STR_NPOS ? bytes : str_sub(bytes, 0, nl);
        if (!k->skip) {
            if (k->line.len + part.len > WATCH_LINE_MAX) {
                k->skip = true;
                array_clear(&k->line);
            } else {
                array_append(&k->line, (const u8 *)part.ptr, part.len);
            }
        }
        if (nl == STR_NPOS) break;
        if (!k->skip)
            apply_watch_line(sink->e, sink->kind, (Str){(const char *)k->line.items, k->line.len});
        array_clear(&k->line);
        k->skip = false;
        bytes = str_sub(bytes, nl + 1, bytes.len);
    }
}

static void poll_watch(KubeEngine *e, KubeKind kind, u64 now_ns) {
    KindState *k = &e->kinds[kind];
    WatchSink sink = {e, kind};
    bool going = http_poll(k->watch, on_watch_bytes, &sink) && !k->relist;
    int status = http_status(k->watch);
    if (status && !k->watch_open) {
        if (status == 200) {
            k->watch_open = true;
            k->watch_retry_ms = e->retry_min_ms;
        } else {
            k->relist = true; // 410 as a status, or anything else: from a list again
            going = false;
        }
    }
    if (going) return;
    const char *err = http_error(k->watch);
    bool cut = err && !k->relist;
    http_free(k->watch);
    k->watch = NULL;
    k->watch_open = false;
    array_clear(&k->line);
    if (k->relist) {
        k->relist = false;
        k->list_wanted = true;
        k->list_due_ns = now_ns;
    } else if (cut) {
        // Cut short: the connection, or the proxy. Again after a delay, from the last version.
        k->watch_due_ns = now_ns + (u64)k->watch_retry_ms * MS;
        k->watch_retry_ms = MIN(k->watch_retry_ms * 2, e->retry_max_ms);
    } else {
        k->watch_due_ns = now_ns; // the server's timeout: open it again at once
    }
}

static void finish_version(KubeEngine *e, u64 now_ns) {
    int status = http_status(e->version);
    const char *err = http_error(e->version);
    ArenaMark scratch = scratch_begin(NULL);
    Str body = {(const char *)e->version_body.items, e->version_body.len};
    char message[600];
    http_free(e->version);
    e->version = NULL;
    if (err || status != 200) {
        Str said = err ? str_from_cstr(err) : kube_error_message(scratch.arena, body);
        snprintf(message, sizeof message, "the cluster of %s did not answer: %.*s", e->context,
                 STR_ARG(said));
        array_clear(&e->version_body);
        scratch_end(scratch);
        fail_at(e, message, now_ns);
        return;
    }
    // {"major": "1", "minor": "31", "gitVersion": "v1.31.2", ...}
    JsonValue *root = json_parse(scratch.arena, body, NULL);
    Str v = kube_clean(scratch.arena, json_str(json_get(root, "gitVersion"), S("")), 60);
    snprintf(e->server_version, sizeof e->server_version, "%.*s", STR_ARG(v));
    array_clear(&e->version_body);
    scratch_end(scratch);
    e->state = KUBE_READY;
    e->error[0] = 0;
    e->retry_ms = e->retry_min_ms;
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        e->kinds[k].listed = false;
        e->kinds[k].list_wanted = true;
        e->kinds[k].list_due_ns = now_ns;
        e->kinds[k].watch_retry_ms = e->retry_min_ms;
    }
    e->changed = true;
}

static void on_version_body(void *user, Str bytes) {
    KubeEngine *e = user;
    if (e->version_body.len + bytes.len <= KB(64))
        array_append(&e->version_body, (const u8 *)bytes.ptr, bytes.len);
}

bool kube_engine_poll(KubeEngine *e, u64 now_ns) {
    e->changed = false;
    switch (e->state) {
    case KUBE_CONFIG:
        poll_config(e, now_ns);
        break;
    case KUBE_CONNECTING:
        if (e->version && !http_poll(e->version, on_version_body, e)) finish_version(e, now_ns);
        if (e->state == KUBE_CONNECTING) poll_proxy_start(e, now_ns);
        break;
    case KUBE_READY:
        // The proxy going away ends everything.
        if (e->child && read_child(e)) {
            char said[400], message[700];
            child_message(e, "proxy", said, sizeof said);
            snprintf(message, sizeof message, "kubectl proxy ended%s%s", said[0] ? ": " : "", said);
            fail_at(e, message, now_ns);
            break;
        }
        array_clear(&e->child_out);
        for (u32 kind = 0; kind < KUBE_KIND_COUNT && e->state == KUBE_READY; kind++) {
            KindState *k = &e->kinds[kind];
            if (k->list && !http_poll(k->list, on_list_body, k)) finish_list(e, kind, now_ns);
            if (e->state != KUBE_READY) break;
            if (k->watch) poll_watch(e, kind, now_ns);
            if (!k->list && !k->watch && (k->list_wanted || k->list_due_ns) &&
                now_ns >= k->list_due_ns) {
                k->list_due_ns = 0;
                start_list(e, kind);
            } else if (!k->list && !k->watch && k->version[0] && k->watch_due_ns &&
                       now_ns >= k->watch_due_ns) {
                k->watch_due_ns = 0;
                start_watch(e, kind);
            }
        }
        break;
    case KUBE_FAILED:
        if (now_ns >= e->retry_ns) {
            if (e->has_config && e->context[0])
                start_proxy(e, now_ns);
            else
                start_config(e, now_ns);
        }
        break;
    }
    return e->changed;
}

u32 kube_engine_wait_ms(KubeEngine *e, u32 ms, u64 now_ns) {
    u64 due = UINT64_MAX;
    if (e->state == KUBE_FAILED) due = e->retry_ns;
    if (e->state == KUBE_CONNECTING && !e->version) due = e->connect_deadline_ns;
    if (e->state == KUBE_READY) {
        for (u32 kind = 0; kind < KUBE_KIND_COUNT; kind++) {
            const KindState *k = &e->kinds[kind];
            if (k->list || k->watch) continue;
            if (k->list_wanted || k->list_due_ns) due = MIN(due, k->list_due_ns);
            if (k->watch_due_ns) due = MIN(due, k->watch_due_ns);
        }
    }
    if (due == UINT64_MAX) return ms;
    if (due <= now_ns) return 0;
    u64 wait = (due - now_ns + MS - 1) / MS;
    return wait < ms ? (u32)wait : ms;
}
