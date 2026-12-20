// A Docker Engine API with scripted answers on a Unix socket, for the tests and
// `make smoke-containers`; run as `docker` (a link named so), the command-line program.
//
// Server:
//
//   fake_docker --socket PATH --scenario FILE [--api VERSION] [--hangup-events MS]
//               [--cut PREFIX] [--hangup-after N] [--delay-ms N] [--count-file PATH]
//               [--engine podman]
//
// Removes a stale file at PATH, listens there, prints "ready\n" on stdout once listening and
// serves any number of connections at once, single-threaded. It ends when its stdin, if that is
// a pipe, reaches its end (process_stop closes it), or on SIGTERM or SIGINT; it then removes the
// socket. Replies have a Content-Length; GET /events is a chunked reply that never ends, one JSON
// object per line, as Docker sends it. Paths are taken with or without a /vX.Y prefix:
//
//   GET    /_ping                     "OK"
//   GET    /version                   Version "27.3.1-fake", ApiVersion --api (default 1.47);
//                                     with --engine podman, as Podman answers: Version
//                                     "5.2.0-fake", ApiVersion 1.41, a "Podman Engine" component
//   GET    /libpod/pods/json          --engine podman only: the pods named by the containers
//   GET    /containers/json[?all=1]   the list; without all=1 only running containers
//   GET    /containers/ID/json        the inspect reply
//   GET    /containers/ID/stats       one cgroup v2 sample; the counters grow with real time
//                                     so that docker stats' formula gives the scenario's cpu
//   GET    /containers/ID/logs        the scenario's lines, plain text, one per line;
//                                     timestamps=1 prefixes RFC 3339 times, tail=N the last N
//   GET    /events[?since=S[.NNN]]    events from now on; with since= first those recorded at
//                                     or after S (seconds since 1970, a fraction allowed)
//   POST   /containers/ID/start       running, event "start"; 304 when it already runs
//   POST   /containers/ID/stop        exited, events "stop" then "die"; 304 when not running
//   POST   /containers/ID/restart     running, event "restart"
//   DELETE /containers/ID[?force=1]   gone, event "destroy"; 409 when running and not forced
//   anything else, or an unknown ID   404 {"message": "..."}
//
// ID is a full id, a unique prefix of one (3 characters or more), or a container name.
//
//   --hangup-events MS  every events stream is ended (its last chunk sent) MS after it opened
//   --cut PREFIX        a reply to a path starting with PREFIX (without /vX.Y) announces its
//                       whole length, sends half of its body and closes the connection
//   --hangup-after N    when the Nth request in total arrives, every connection is closed,
//                       that one unanswered; afterwards the server keeps serving normally
//   --delay-ms N        every reply but the events stream waits N ms before it is sent
//   --count-file PATH   at exit, the number of requests served is written there
//   --engine podman     answers as Podman does (above)
//   FAKE_DOCKER_VERBOSE in the environment: every request line goes to stderr
//
// The scenario is JSON:
//
//   {"containers": [{
//      "name": "shop-backend-1",              required
//      "id": "...",                           default: hex SHA-256 of the name
//      "project": "shop",                     absent: a standalone container, no Compose labels
//      "service": "backend",                  default: the name
//      "image": "ghcr.io/acme/shop-backend:1.4",
//      "state": "running",                    running exited restarting paused created dead
//      "health": "healthy",                   healthy unhealthy starting; absent: no check
//      "exit_code": 0,
//      "ports": [[8080, 9020], [5432]],       [private, public] or [private]
//      "networks": ["shop_default"],          default: PROJECT_default, else "bridge"
//      "aliases": {"shop_default": ["db"]},   more aliases; the service name and the short id
//                                             are always aliases on every network, as Compose
//      "env": ["NAME=value"],
//      "depends_on": ["postgres"],            com.docker.compose.depends_on
//      "labels": {"key": "value"},            more labels
//      "config_files": "/srv/shop/docker-compose.prod.yml",
//      "working_dir": "/srv/shop",
//      "command": ["node", "server.js"],      Path and Args; default the image's base name
//      "mounts": [["volume", "NAME", "/dest"], ["bind", "/src", "/dest", "ro"]],
//      "restart": "unless-stopped",           default "unless-stopped", standalone "no"
//      "memory_limit_mb": 512, "cpus": 1.5,   HostConfig.Memory and NanoCpus; default none
//      "cpu": 0.7, "memory_mb": 94,           what the stats show while running
//      "logs": ["line"],
//      "pod": "web", "infra": true}],         Podman: its pod, and whether it is the pod's
//                                             infra container
//    "events": [{"after_ms": 500, "container": "name or id", "action": "die"}]}
//
// Scheduled events are applied to the state when they fire (die, stop, kill: exited; start,
// restart, unpause: running; pause: paused; destroy: gone; "health_status: X": health X).
//
// Command line, when the program's name is `docker`, against the socket of DOCKER_HOST
// (unix://):
//
//   docker logs [--follow] [--timestamps] [--tail N] ID   the logs; --follow then waits forever
//   docker exec [-it] ID ...                              "fake shell in ID", then "$ " and
//                                                         every line read echoed, until EOF
//   docker compose ARGS...                                prints "docker compose ARGS..."
//   docker ANYTHING                                       prints "fake docker: ANYTHING"
//
// When it is named `podman`, the same against CONTAINER_HOST, and:
//
//   podman machine inspect      FAKE_PODMAN_MACHINE "running:NAME:PATH" or "stopped:NAME": one
//                               machine, as JSON; unset: no machine, an error and exit code 125
//   podman system service --time=0 unix://PATH
//                               serves FAKE_PODMAN_SCENARIO at PATH as --engine podman (set
//                               but empty: ends at once, silent), and
//                               writes its pid to the file FAKE_PODMAN_PID names, if set
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/sha256.h"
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
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CONNS 256
#define MAX_HEAD KB(64)
#define MAX_NETS 32

typedef enum CState {
    ST_CREATED,
    ST_RUNNING,
    ST_PAUSED,
    ST_RESTARTING,
    ST_EXITED,
    ST_DEAD,
} CState;

static const char *const k_state_names[] = {"created",    "running", "paused",
                                            "restarting", "exited",  "dead"};

typedef struct Ctr {
    const JsonValue *v;
    char id[65], short_id[13];
    Str name, project, service, image;
    Str pod; // Podman
    bool infra;
    CState state;
    char health[16];
    i32 exit_code;
    bool removed;
    i64 created_s, started_s, finished_s;
    f64 cpu, memory_mb;
    u64 cpu_base;
    Str nets[MAX_NETS];
    char ips[MAX_NETS][24];
    u32 net_count;
} Ctr;

typedef struct Scheduled {
    u64 after_ms;
    Str container, action;
    bool done;
} Scheduled;

typedef struct Logged {
    i64 time_ns;
    char *line; // malloc'd, ends with '\n'
} Logged;

typedef struct Conn {
    int fd;
    ByteBuf in, out, held;
    bool events, close_after, busy;
    u64 events_until_ns, ready_ns;
} Conn;

static Arena *g_arena;
static Array(Ctr) g_ctrs;
static Array(Scheduled) g_scheduled;
static Array(Logged) g_log;
static Str g_net_names[256];
static u32 g_net_hosts[256], g_net_count;
static Conn *g_conns[MAX_CONNS];
static const char *g_api = "1.47";
static bool g_podman;
static const char *g_cut;
static u64 g_hangup_events_ms, g_hangup_after, g_delay_ms, g_requests;
static u64 g_start_mono;
static i64 g_start_wall;
static volatile sig_atomic_t g_quit;

static i64 wall_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i64)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void put(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static void putf(ByteBuf *b, const char *fmt, ...) WYE_PRINTF(2, 3);
static void putf(ByteBuf *b, const char *fmt, ...) {
    char tmp[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) array_append(b, (const u8 *)tmp, MIN((usize)n, sizeof tmp - 1));
}

static void rfc3339(i64 seconds, i64 nanos, char *out, usize cap) {
    time_t t = (time_t)seconds;
    struct tm tm;
    gmtime_r(&t, &tm);
    char base[32];
    strftime(base, sizeof base, "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(out, cap, "%s.%09lldZ", base, (long long)nanos);
}

// --- the scenario ------------------------------------------------------------------------

static Str jstr(const JsonValue *v, const char *key) {
    return json_str(json_get(v, key), (Str){0});
}

static u32 net_index(Str name) {
    for (u32 i = 0; i < g_net_count; i++)
        if (str_eq(g_net_names[i], name)) return i;
    if (g_net_count == ARRAY_LEN(g_net_names)) return g_net_count - 1;
    g_net_names[g_net_count] = name;
    return g_net_count++;
}

static CState parse_state(Str s) {
    for (u32 i = 0; i < ARRAY_LEN(k_state_names); i++)
        if (str_eq(s, str_from_cstr(k_state_names[i]))) return (CState)i;
    return ST_RUNNING;
}

static bool load_scenario(const char *path) {
    Str text;
    if (!os_read_file(g_arena, path, &text)) {
        fprintf(stderr, "fake_docker: cannot read %s\n", path);
        return false;
    }
    Str error = {0};
    JsonValue *root = json_parse(g_arena, text, &error);
    if (!root) {
        fprintf(stderr, "fake_docker: %s: %.*s\n", path, STR_ARG(error));
        return false;
    }
    JsonValue *list = json_get(root, "containers");
    for (u32 i = 0; list && i < list->item_count; i++) {
        const JsonValue *v = list->items[i];
        Ctr c = {.v = v};
        c.name = jstr(v, "name");
        if (!c.name.len) continue;
        Str id = jstr(v, "id");
        if (id.len) {
            snprintf(c.id, sizeof c.id, "%.*s", (int)MIN(id.len, 64), id.ptr);
        } else {
            Sha256 h;
            sha256_init(&h);
            sha256_update(&h, c.name.ptr, c.name.len);
            sha256_finish(&h, c.id);
        }
        snprintf(c.short_id, sizeof c.short_id, "%.12s", c.id);
        c.project = jstr(v, "project");
        c.pod = jstr(v, "pod");
        c.infra = json_bool(json_get(v, "infra"), false);
        c.service = jstr(v, "service");
        if (!c.service.len) c.service = c.name;
        c.image = jstr(v, "image");
        if (!c.image.len) c.image = S("busybox:latest");
        c.state = parse_state(jstr(v, "state"));
        snprintf(c.health, sizeof c.health, "%.*s", STR_ARG(jstr(v, "health")));
        c.exit_code = (i32)json_int(json_get(v, "exit_code"), 0);
        if (c.state == ST_RESTARTING && !json_get(v, "exit_code")) c.exit_code = 1;
        c.created_s = g_start_wall - 3 * 86400 - (i64)i * 97;
        c.started_s =
            c.state == ST_RESTARTING ? g_start_wall - 5 : g_start_wall - 3 * 3600 - (i64)i * 61;
        c.finished_s = c.state == ST_EXITED || c.state == ST_DEAD ? g_start_wall - 2 * 3600 : 0;
        c.cpu = json_num(json_get(v, "cpu"), 0.5);
        c.memory_mb = json_num(json_get(v, "memory_mb"), 32);
        c.cpu_base = 40000000000ull * (i + 1);
        JsonValue *nets = json_get(v, "networks");
        for (u32 n = 0; nets && n < nets->item_count && c.net_count < MAX_NETS; n++) {
            Str name = json_str(nets->items[n], (Str){0});
            if (name.len) c.nets[c.net_count++] = name;
        }
        if (!c.net_count)
            c.nets[c.net_count++] =
                c.project.len ? str_fmt(g_arena, "%.*s_default", STR_ARG(c.project)) : S("bridge");
        for (u32 n = 0; n < c.net_count; n++) {
            u32 ni = net_index(c.nets[n]);
            snprintf(c.ips[n], sizeof c.ips[n], "172.%u.0.%u", 18 + ni % 200,
                     2 + g_net_hosts[ni]++ % 250);
        }
        array_push(&g_ctrs, c);
    }
    JsonValue *events = json_get(root, "events");
    for (u32 i = 0; events && i < events->item_count; i++) {
        const JsonValue *v = events->items[i];
        Scheduled s = {.after_ms = (u64)json_int(json_get(v, "after_ms"), 0),
                       .container = jstr(v, "container"),
                       .action = jstr(v, "action")};
        if (s.container.len && s.action.len) array_push(&g_scheduled, s);
    }
    return true;
}

static Ctr *find_ctr(Str key) {
    if (!key.len) return NULL;
    Ctr *prefix = NULL;
    u32 matches = 0;
    for (usize i = 0; i < g_ctrs.len; i++) {
        Ctr *c = &g_ctrs.items[i];
        if (c->removed) continue;
        if (str_eq(c->name, key) || str_eq(str_from_cstr(c->id), key)) return c;
        if (key.len >= 3 && str_starts_with(str_from_cstr(c->id), key)) {
            prefix = c;
            matches++;
        }
    }
    return matches == 1 ? prefix : NULL;
}

// --- JSON of a container ------------------------------------------------------------------

static void wstr(JsonWriter *w, const char *key, Str value) {
    json_key(w, key);
    json_write_str(w, value);
}

static void wcstr(JsonWriter *w, const char *key, const char *value) {
    wstr(w, key, str_from_cstr(value));
}

static void wint(JsonWriter *w, const char *key, i64 value) {
    json_key(w, key);
    json_write_int(w, value);
}

static void wbool(JsonWriter *w, const char *key, bool value) {
    json_key(w, key);
    json_write_bool(w, value);
}

static Str image_base(Str image) {
    usize at;
    usize digest = str_find_char(image, '@');
    if (digest != STR_NPOS) image = str_sub(image, 0, digest);
    for (at = image.len; at > 0 && image.ptr[at - 1] != '/'; at--) {
    }
    Str base = str_sub(image, at, image.len);
    usize colon = str_find_char(base, ':');
    return colon == STR_NPOS ? base : str_sub(base, 0, colon);
}

static Str image_id(Str image) {
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, image.ptr, image.len);
    sha256_finish(&h, hex);
    return str_fmt(g_arena, "sha256:%s", hex);
}

static Str command_text(const Ctr *c) {
    JsonValue *cmd = json_get(c->v, "command");
    if (!cmd || !cmd->item_count) return image_base(c->image);
    ByteBuf b = {0};
    for (u32 i = 0; i < cmd->item_count; i++) {
        if (i) array_push(&b, ' ');
        put(&b, json_str(cmd->items[i], (Str){0}));
    }
    Str s = str_dup(g_arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

static void ago(i64 seconds, char *out, usize cap) {
    if (seconds < 1)
        snprintf(out, cap, "Less than a second");
    else if (seconds < 60)
        snprintf(out, cap, "%lld seconds", (long long)seconds);
    else if (seconds < 120)
        snprintf(out, cap, "About a minute");
    else if (seconds < 3600)
        snprintf(out, cap, "%lld minutes", (long long)(seconds / 60));
    else if (seconds < 7200)
        snprintf(out, cap, "About an hour");
    else if (seconds < 48 * 3600)
        snprintf(out, cap, "%lld hours", (long long)(seconds / 3600));
    else
        snprintf(out, cap, "%lld days", (long long)(seconds / 86400));
}

static void status_text(const Ctr *c, char *out, usize cap) {
    i64 now = wall_ns() / 1000000000;
    char span[64];
    switch (c->state) {
    case ST_CREATED:
        snprintf(out, cap, "Created");
        return;
    case ST_RUNNING:
    case ST_PAUSED: {
        ago(now - c->started_s, span, sizeof span);
        const char *h = !strcmp(c->health, "healthy")     ? " (healthy)"
                        : !strcmp(c->health, "unhealthy") ? " (unhealthy)"
                        : !strcmp(c->health, "starting")  ? " (health: starting)"
                                                          : "";
        snprintf(out, cap, "Up %s%s", span, c->state == ST_PAUSED ? " (Paused)" : h);
        return;
    }
    case ST_RESTARTING:
        ago(now - c->started_s, span, sizeof span);
        snprintf(out, cap, "Restarting (%d) %s ago", c->exit_code, span);
        return;
    case ST_EXITED:
    case ST_DEAD:
        ago(now - c->finished_s, span, sizeof span);
        snprintf(out, cap, "%s (%d) %s ago", c->state == ST_DEAD ? "Dead" : "Exited", c->exit_code,
                 span);
        return;
    }
}

static void write_labels(JsonWriter *w, const Ctr *c) {
    json_key(w, "Labels");
    json_begin_object(w);
    if (c->project.len) {
        Str cf = jstr(c->v, "config_files"), wd = jstr(c->v, "working_dir");
        wcstr(w, "com.docker.compose.config-hash", "4f2b0c7a9d1e3f5a6b8c0d2e4f6a8b0c");
        wcstr(w, "com.docker.compose.container-number", "1");
        JsonValue *deps = json_get(c->v, "depends_on");
        ByteBuf b = {0};
        for (u32 i = 0; deps && i < deps->item_count; i++) {
            if (i) array_push(&b, ',');
            putf(&b, "%.*s:service_started:false", STR_ARG(json_str(deps->items[i], (Str){0})));
        }
        wstr(w, "com.docker.compose.depends_on", (Str){(const char *)b.items, b.len});
        array_free(&b);
        wstr(w, "com.docker.compose.image", image_id(c->image));
        wcstr(w, "com.docker.compose.oneoff", "False");
        wstr(w, "com.docker.compose.project", c->project);
        if (cf.len) wstr(w, "com.docker.compose.project.config_files", cf);
        if (wd.len) wstr(w, "com.docker.compose.project.working_dir", wd);
        wstr(w, "com.docker.compose.service", c->service);
        wcstr(w, "com.docker.compose.version", "2.29.7");
    }
    JsonValue *labels = json_get(c->v, "labels");
    for (u32 i = 0; labels && i < labels->member_count; i++) {
        json_key(w, str_cstr(g_arena, labels->members[i].key));
        json_write_str(w, json_str(labels->members[i].value, (Str){0}));
    }
    json_end_object(w);
}

static void write_mounts(JsonWriter *w, const Ctr *c) {
    json_key(w, "Mounts");
    json_begin_array(w);
    JsonValue *mounts = json_get(c->v, "mounts");
    for (u32 i = 0; mounts && i < mounts->item_count; i++) {
        const JsonValue *m = mounts->items[i];
        Str type = json_str(json_at(m, 0), S("volume")), src = json_str(json_at(m, 1), (Str){0});
        Str dst = json_str(json_at(m, 2), (Str){0}), mode = json_str(json_at(m, 3), S("rw"));
        bool volume = str_eq(type, S("volume"));
        json_begin_object(w);
        wstr(w, "Type", type);
        if (volume) {
            wstr(w, "Name", src);
            wstr(w, "Source", str_fmt(g_arena, "/var/lib/docker/volumes/%.*s/_data", STR_ARG(src)));
            wcstr(w, "Driver", "local");
        } else {
            wstr(w, "Source", src);
        }
        wstr(w, "Destination", dst);
        wstr(w, "Mode", volume ? S("z") : str_eq(mode, S("ro")) ? S("ro") : S(""));
        wbool(w, "RW", !str_eq(mode, S("ro")));
        wcstr(w, "Propagation", volume ? "" : "rprivate");
        json_end_object(w);
    }
    json_end_array(w);
}

static void write_networks(JsonWriter *w, const Ctr *c, bool aliases) {
    json_key(w, "Networks");
    json_begin_object(w);
    bool up = c->state == ST_RUNNING || c->state == ST_PAUSED;
    JsonValue *extra = json_get(c->v, "aliases");
    for (u32 n = 0; n < c->net_count; n++) {
        json_key(w, str_cstr(g_arena, c->nets[n]));
        json_begin_object(w);
        if (aliases) {
            json_key(w, "Aliases");
            json_begin_array(w);
            if (c->project.len) json_write_str(w, c->name);
            if (c->project.len) json_write_str(w, c->service);
            JsonValue *more = NULL;
            for (u32 i = 0; extra && i < extra->member_count; i++)
                if (str_eq(extra->members[i].key, c->nets[n])) more = extra->members[i].value;
            for (u32 i = 0; more && i < more->item_count; i++)
                json_write_str(w, json_str(more->items[i], (Str){0}));
            json_write_str(w, str_from_cstr(c->short_id));
            json_end_array(w);
        } else {
            json_key(w, "IPAMConfig");
            json_write_null(w);
            json_key(w, "Links");
            json_write_null(w);
            json_key(w, "Aliases");
            json_write_null(w);
        }
        Sha256 h;
        char hex[65];
        sha256_init(&h);
        sha256_update(&h, c->nets[n].ptr, c->nets[n].len);
        sha256_finish(&h, hex);
        wcstr(w, "NetworkID", hex);
        wcstr(w, "EndpointID", up ? c->id : "");
        wcstr(w, "Gateway", up ? "172.18.0.1" : "");
        wcstr(w, "IPAddress", up ? c->ips[n] : "");
        wint(w, "IPPrefixLen", up ? 16 : 0);
        wcstr(w, "MacAddress", up ? "02:42:ac:12:00:02" : "");
        json_end_object(w);
    }
    json_end_object(w);
}

static void write_list_item(JsonWriter *w, const Ctr *c) {
    char status[128];
    status_text(c, status, sizeof status);
    json_begin_object(w);
    wcstr(w, "Id", c->id);
    json_key(w, "Names");
    json_begin_array(w);
    json_write_str(w, str_fmt(g_arena, "/%.*s", STR_ARG(c->name)));
    json_end_array(w);
    wstr(w, "Image", c->image);
    wstr(w, "ImageID", image_id(c->image));
    wstr(w, "Command", command_text(c));
    wint(w, "Created", c->created_s);
    json_key(w, "Ports");
    json_begin_array(w);
    JsonValue *ports = json_get(c->v, "ports");
    for (u32 i = 0; ports && i < ports->item_count; i++) {
        i64 priv = json_int(json_at(ports->items[i], 0), 0);
        i64 pub = json_int(json_at(ports->items[i], 1), 0);
        // A published port is listed for IPv4 and IPv6, as Docker does.
        for (int v6 = 0; v6 < (pub ? 2 : 1); v6++) {
            json_begin_object(w);
            if (pub) wcstr(w, "IP", v6 ? "::" : "0.0.0.0");
            wint(w, "PrivatePort", priv);
            if (pub) wint(w, "PublicPort", pub);
            wcstr(w, "Type", "tcp");
            json_end_object(w);
        }
    }
    json_end_array(w);
    write_labels(w, c);
    wcstr(w, "State", k_state_names[c->state]);
    wcstr(w, "Status", status);
    json_key(w, "HostConfig");
    json_begin_object(w);
    wstr(w, "NetworkMode", c->nets[0]);
    json_end_object(w);
    json_key(w, "NetworkSettings");
    json_begin_object(w);
    write_networks(w, c, false);
    json_end_object(w);
    write_mounts(w, c);
    json_end_object(w);
}

static void write_inspect(JsonWriter *w, const Ctr *c) {
    char created[64], started[64], finished[64];
    rfc3339(c->created_s, 123456789, created, sizeof created);
    rfc3339(c->started_s, 987654321, started, sizeof started);
    if (c->finished_s)
        rfc3339(c->finished_s, 5000000, finished, sizeof finished);
    else
        snprintf(finished, sizeof finished, "0001-01-01T00:00:00Z");
    json_begin_object(w);
    wcstr(w, "Id", c->id);
    wcstr(w, "Created", created);
    JsonValue *cmd = json_get(c->v, "command");
    wstr(w, "Path",
         cmd && cmd->item_count ? json_str(cmd->items[0], (Str){0})
                                : str_fmt(g_arena, "%.*s", STR_ARG(image_base(c->image))));
    json_key(w, "Args");
    json_begin_array(w);
    for (u32 i = 1; cmd && i < cmd->item_count; i++)
        json_write_str(w, json_str(cmd->items[i], (Str){0}));
    json_end_array(w);
    json_key(w, "State");
    json_begin_object(w);
    wcstr(w, "Status", k_state_names[c->state]);
    wbool(w, "Running", c->state == ST_RUNNING || c->state == ST_PAUSED);
    wbool(w, "Paused", c->state == ST_PAUSED);
    wbool(w, "Restarting", c->state == ST_RESTARTING);
    wbool(w, "OOMKilled", false);
    wbool(w, "Dead", c->state == ST_DEAD);
    wint(w, "Pid", c->state == ST_RUNNING ? 4000 + (i64)(c - g_ctrs.items) : 0);
    wint(w, "ExitCode", c->exit_code);
    wcstr(w, "Error", "");
    wcstr(w, "StartedAt", started);
    wcstr(w, "FinishedAt", finished);
    if (c->health[0]) {
        json_key(w, "Health");
        json_begin_object(w);
        wcstr(w, "Status", c->health);
        wint(w, "FailingStreak", !strcmp(c->health, "unhealthy") ? 3 : 0);
        json_key(w, "Log");
        json_begin_array(w);
        json_begin_object(w);
        wcstr(w, "Start", started);
        wcstr(w, "End", started);
        wint(w, "ExitCode", !strcmp(c->health, "unhealthy") ? 1 : 0);
        wcstr(w, "Output", !strcmp(c->health, "unhealthy") ? "connection refused\n" : "ok\n");
        json_end_object(w);
        json_end_array(w);
        json_end_object(w);
    }
    json_end_object(w);
    wstr(w, "Image", image_id(c->image));
    wstr(w, "Name", str_fmt(g_arena, "/%.*s", STR_ARG(c->name)));
    wint(w, "RestartCount", c->state == ST_RESTARTING ? 7 : 0);
    wcstr(w, "Driver", "overlay2");
    wcstr(w, "Platform", "linux");
    json_key(w, "HostConfig");
    json_begin_object(w);
    wstr(w, "NetworkMode", c->nets[0]);
    json_key(w, "RestartPolicy");
    json_begin_object(w);
    wstr(w, "Name",
         jstr(c->v, "restart").len ? jstr(c->v, "restart")
         : c->project.len          ? S("unless-stopped")
                                   : S("no"));
    wint(w, "MaximumRetryCount", 0);
    json_end_object(w);
    wint(w, "Memory", json_int(json_get(c->v, "memory_limit_mb"), 0) * 1048576);
    wint(w, "NanoCpus", (i64)(json_num(json_get(c->v, "cpus"), 0) * 1e9));
    json_end_object(w);
    write_mounts(w, c);
    json_key(w, "Config");
    json_begin_object(w);
    wstr(w, "Hostname", str_from_cstr(c->short_id));
    wbool(w, "Tty", false);
    wbool(w, "OpenStdin", false);
    json_key(w, "Env");
    json_begin_array(w);
    JsonValue *env = json_get(c->v, "env");
    for (u32 i = 0; env && i < env->item_count; i++)
        json_write_str(w, json_str(env->items[i], (Str){0}));
    json_write_str(w, S("PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"));
    json_end_array(w);
    json_key(w, "Cmd");
    json_begin_array(w);
    for (u32 i = 0; cmd && i < cmd->item_count; i++)
        json_write_str(w, json_str(cmd->items[i], (Str){0}));
    json_end_array(w);
    if (c->health[0]) {
        json_key(w, "Healthcheck");
        json_begin_object(w);
        json_key(w, "Test");
        json_begin_array(w);
        json_write_str(w, S("CMD-SHELL"));
        json_write_str(w, S("wget -qO- http://localhost/health || exit 1"));
        json_end_array(w);
        wint(w, "Interval", 30000000000);
        json_end_object(w);
    }
    wstr(w, "Image", c->image);
    wstr(w, "WorkingDir", S("/app"));
    write_labels(w, c);
    json_end_object(w);
    json_key(w, "NetworkSettings");
    json_begin_object(w);
    wcstr(w, "SandboxID", c->id);
    write_networks(w, c, true);
    json_end_object(w);
    json_end_object(w);
}

static void write_stats(JsonWriter *w, const Ctr *c) {
    bool up = c->state == ST_RUNNING;
    i64 now = wall_ns();
    char read[64];
    rfc3339(now / 1000000000, now % 1000000000, read, sizeof read);
    u64 mono = os_now_ns();
    // system_cpu_usage counts every CPU, so the container's share of one CPU is cpu / 100.
    u64 online = 4, system = 1000000000000000ull + mono * online;
    u64 total = c->cpu_base + (u64)((f64)(mono - g_start_mono) * c->cpu / 100.0);
    u64 inactive = 16ull << 20;
    u64 usage = (u64)(c->memory_mb * 1048576.0) + inactive;
    i64 limit = json_int(json_get(c->v, "memory_limit_mb"), 0) * 1048576;
    json_begin_object(w);
    wcstr(w, "read", read);
    wcstr(w, "preread", "0001-01-01T00:00:00Z");
    json_key(w, "pids_stats");
    json_begin_object(w);
    if (up) wint(w, "current", 12);
    json_end_object(w);
    wint(w, "num_procs", 0);
    json_key(w, "cpu_stats");
    json_begin_object(w);
    json_key(w, "cpu_usage");
    json_begin_object(w);
    wint(w, "total_usage", up ? (i64)total : 0);
    wint(w, "usage_in_kernelmode", up ? (i64)(total / 4) : 0);
    wint(w, "usage_in_usermode", up ? (i64)(total - total / 4) : 0);
    json_end_object(w);
    if (up) {
        wint(w, "system_cpu_usage", (i64)system);
        wint(w, "online_cpus", (i64)online);
    }
    json_key(w, "throttling_data");
    json_begin_object(w);
    wint(w, "periods", 0);
    wint(w, "throttled_periods", 0);
    wint(w, "throttled_time", 0);
    json_end_object(w);
    json_end_object(w);
    json_key(w, "precpu_stats");
    json_begin_object(w);
    json_key(w, "cpu_usage");
    json_begin_object(w);
    wint(w, "total_usage", 0);
    wint(w, "usage_in_kernelmode", 0);
    wint(w, "usage_in_usermode", 0);
    json_end_object(w);
    json_key(w, "throttling_data");
    json_begin_object(w);
    wint(w, "periods", 0);
    wint(w, "throttled_periods", 0);
    wint(w, "throttled_time", 0);
    json_end_object(w);
    json_end_object(w);
    json_key(w, "memory_stats");
    json_begin_object(w);
    if (up) {
        wint(w, "usage", (i64)usage);
        json_key(w, "stats");
        json_begin_object(w);
        wint(w, "active_anon", 0);
        wint(w, "active_file", (i64)(8ull << 20));
        wint(w, "anon", (i64)(usage - inactive));
        wint(w, "file", (i64)(inactive + (8ull << 20)));
        wint(w, "inactive_anon", (i64)(usage - inactive));
        wint(w, "inactive_file", (i64)inactive);
        json_end_object(w);
        wint(w, "limit", limit ? limit : 8589934592);
    }
    json_end_object(w);
    wstr(w, "name", str_fmt(g_arena, "/%.*s", STR_ARG(c->name)));
    wcstr(w, "id", c->id);
    if (up) {
        json_key(w, "networks");
        json_begin_object(w);
        json_key(w, "eth0");
        json_begin_object(w);
        wint(w, "rx_bytes", 1048576);
        wint(w, "tx_bytes", 524288);
        json_end_object(w);
        json_end_object(w);
    }
    json_end_object(w);
}

// --- events ------------------------------------------------------------------------------

static void send_chunk(Conn *conn, Str line) {
    putf(&conn->out, "%zx\r\n", line.len);
    put(&conn->out, line);
    put(&conn->out, S("\r\n"));
}

static void emit_event(Ctr *c, const char *action) {
    i64 now = wall_ns();
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    wcstr(&w, "status", action);
    wcstr(&w, "id", c->id);
    wstr(&w, "from", c->image);
    wcstr(&w, "Type", "container");
    wcstr(&w, "Action", action);
    json_key(&w, "Actor");
    json_begin_object(&w);
    wcstr(&w, "ID", c->id);
    json_key(&w, "Attributes");
    json_begin_object(&w);
    if (c->project.len) {
        wstr(&w, "com.docker.compose.project", c->project);
        wstr(&w, "com.docker.compose.service", c->service);
    }
    if (!strcmp(action, "die")) wint(&w, "exitCode", c->exit_code);
    wstr(&w, "image", c->image);
    wstr(&w, "name", c->name);
    json_end_object(&w);
    json_end_object(&w);
    wcstr(&w, "scope", "local");
    wint(&w, "time", now / 1000000000);
    wint(&w, "timeNano", now);
    json_end_object(&w);
    array_push(&b, '\n');
    char *line = malloc(b.len + 1);
    memcpy(line, b.items, b.len);
    line[b.len] = 0;
    array_push(&g_log, ((Logged){now, line}));
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i] && g_conns[i]->events && !g_conns[i]->close_after)
            send_chunk(g_conns[i], (Str){line, b.len});
    array_free(&b);
}

// What an event means for the state, when it comes from the scenario rather than an action.
static void apply_event(Ctr *c, Str action) {
    i64 now = wall_ns() / 1000000000;
    if (str_eq(action, S("die")) || str_eq(action, S("stop")) || str_eq(action, S("kill"))) {
        c->state = ST_EXITED;
        c->finished_s = now;
    } else if (str_eq(action, S("start")) || str_eq(action, S("restart")) ||
               str_eq(action, S("unpause"))) {
        c->state = ST_RUNNING;
        c->started_s = now;
    } else if (str_eq(action, S("pause"))) {
        c->state = ST_PAUSED;
    } else if (str_starts_with(action, S("health_status: "))) {
        snprintf(c->health, sizeof c->health, "%.*s", STR_ARG(str_sub(action, 15, action.len)));
    }
    emit_event(c, str_cstr(g_arena, action));
    if (str_eq(action, S("destroy"))) c->removed = true;
}

// --- HTTP --------------------------------------------------------------------------------

static const char *reason(int status) {
    switch (status) {
    case 200:
        return "OK";
    case 204:
        return "No Content";
    case 304:
        return "Not Modified";
    case 400:
        return "Bad Request";
    case 404:
        return "Not Found";
    case 409:
        return "Conflict";
    default:
        return "Internal Server Error";
    }
}

// The Date header, RFC 1123 in GMT, from the real clock. Day and month names are written here
// rather than by strftime, which would follow the locale.
static void http_date(char *out, usize cap) {
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(out, cap, "%s, %02d %s %04d %02d:%02d:%02d GMT", days[tm.tm_wday % 7], tm.tm_mday,
             months[tm.tm_mon % 12], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static void reply(Conn *conn, int status, const char *type, Str body, bool cut) {
    ByteBuf *out = g_delay_ms ? &conn->held : &conn->out;
    char date[64];
    http_date(date, sizeof date);
    putf(out, "HTTP/1.1 %d %s\r\nApi-Version: %s\r\n", status, reason(status), g_api);
    if (status != 204 && status != 304) putf(out, "Content-Type: %s\r\n", type);
    putf(out,
         "Docker-Experimental: false\r\nOstype: linux\r\nServer: Docker/27.3.1-fake (linux)\r\n");
    putf(out, "Date: %s\r\n", date);
    if (status != 204 && status != 304) putf(out, "Content-Length: %zu\r\n", body.len);
    if (conn->close_after || cut) put(out, S("Connection: close\r\n"));
    put(out, S("\r\n"));
    put(out, cut ? str_sub(body, 0, body.len / 2) : body);
    if (cut) conn->close_after = true;
    if (g_delay_ms) {
        conn->busy = true;
        conn->ready_ns = os_now_ns() + g_delay_ms * 1000000ull;
    }
}

static void reply_json(Conn *conn, int status, ByteBuf *b, bool cut) {
    array_push(b, '\n');
    reply(conn, status, "application/json", (Str){(const char *)b->items, b->len}, cut);
}

static void reply_message(Conn *conn, int status, Str message, bool cut) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    wstr(&w, "message", message);
    json_end_object(&w);
    reply_json(conn, status, &b, cut);
    array_free(&b);
}

// The value of a query parameter, undecoded (the values used are plain).
static Str query_value(Str query, const char *name) {
    Str key = str_from_cstr(name);
    usize at = 0;
    while (at < query.len) {
        usize end = at;
        while (end < query.len && query.ptr[end] != '&') end++;
        Str pair = str_sub(query, at, end);
        if (str_starts_with(pair, key) && pair.len > key.len && pair.ptr[key.len] == '=')
            return str_sub(pair, key.len + 1, pair.len);
        if (str_eq(pair, key)) return S("");
        at = end + 1;
    }
    return (Str){0};
}

static bool truthy(Str v) {
    return str_eq(v, S("1")) || str_eq(v, S("true")) || str_eq(v, S("True"));
}

// "1700000000" or "1700000000.123456789" into nanoseconds.
static i64 parse_since(Str v) {
    i64 seconds = 0, nanos = 0;
    usize i = 0;
    for (; i < v.len && v.ptr[i] >= '0' && v.ptr[i] <= '9' && seconds < 100000000000; i++)
        seconds = seconds * 10 + (v.ptr[i] - '0');
    if (i < v.len && v.ptr[i] == '.') {
        i64 scale = 100000000;
        for (i++; i < v.len && v.ptr[i] >= '0' && v.ptr[i] <= '9'; i++, scale /= 10)
            nanos += (v.ptr[i] - '0') * scale;
    }
    return seconds * 1000000000 + nanos;
}

static void serve_logs(Conn *conn, const Ctr *c, Str query, bool cut) {
    JsonValue *logs = json_get(c->v, "logs");
    bool stamps = truthy(query_value(query, "timestamps"));
    Str tail = query_value(query, "tail");
    u32 count = logs ? logs->item_count : 0, first = 0;
    if (tail.len && !str_eq(tail, S("all"))) {
        u32 n = (u32)atoi(str_cstr(g_arena, tail));
        if (n < count) first = count - n;
    }
    ByteBuf b = {0};
    for (u32 i = first; i < count; i++) {
        if (stamps) {
            char at[64];
            rfc3339(c->started_s + i, 1000000 * (i64)i, at, sizeof at);
            putf(&b, "%s ", at);
        }
        put(&b, json_str(logs->items[i], (Str){0}));
        array_push(&b, '\n');
    }
    reply(conn, 200, "text/plain; charset=utf-8", (Str){(const char *)b.items, b.len}, cut);
    array_free(&b);
}

static void open_events(Conn *conn, Str query) {
    conn->events = true;
    put(&conn->out, S("HTTP/1.1 200 OK\r\nApi-Version: "));
    put(&conn->out, str_from_cstr(g_api));
    put(&conn->out, S("\r\nContent-Type: application/json\r\nDocker-Experimental: false\r\n"
                      "Ostype: linux\r\nServer: Docker/27.3.1-fake (linux)\r\n"
                      "Transfer-Encoding: chunked\r\n"));
    char date[64];
    http_date(date, sizeof date);
    putf(&conn->out, "Date: %s\r\n\r\n", date);
    Str since = query_value(query, "since");
    if (since.len) {
        i64 from = parse_since(since);
        for (usize i = 0; i < g_log.len; i++)
            if (g_log.items[i].time_ns >= from)
                send_chunk(conn, str_from_cstr(g_log.items[i].line));
    }
    if (g_hangup_events_ms) conn->events_until_ns = os_now_ns() + g_hangup_events_ms * 1000000ull;
}

static void action(Conn *conn, Ctr *c, Str verb, bool cut) {
    i64 now = wall_ns() / 1000000000;
    bool up = c->state == ST_RUNNING || c->state == ST_RESTARTING || c->state == ST_PAUSED;
    if (str_eq(verb, S("start"))) {
        if (c->state == ST_RUNNING) {
            reply(conn, 304, "", S(""), cut);
            return;
        }
        c->state = ST_RUNNING;
        c->started_s = now;
        emit_event(c, "start");
    } else if (str_eq(verb, S("stop"))) {
        if (!up) {
            reply(conn, 304, "", S(""), cut);
            return;
        }
        c->state = ST_EXITED;
        c->exit_code = 0;
        c->finished_s = now;
        emit_event(c, "stop");
        emit_event(c, "die");
    } else {
        c->state = ST_RUNNING;
        c->started_s = now;
        emit_event(c, "restart");
    }
    reply(conn, 204, "", S(""), cut);
}

// Podman's pods, from the containers' "pod": in the order each pod is first named.
static void write_pods(JsonWriter *w) {
    json_begin_array(w);
    for (usize i = 0; i < g_ctrs.len; i++) {
        Str pod = g_ctrs.items[i].pod;
        bool first = pod.len > 0;
        for (usize k = 0; k < i && first; k++) first = !str_eq(g_ctrs.items[k].pod, pod);
        if (!first) continue;
        char id[65];
        Sha256 h;
        sha256_init(&h);
        sha256_update(&h, "pod:", 4);
        sha256_update(&h, pod.ptr, pod.len);
        sha256_finish(&h, id);
        json_begin_object(w);
        wcstr(w, "Id", id);
        json_key(w, "Name");
        json_write_str(w, pod);
        wcstr(w, "Status", "Running");
        const char *infra = "";
        for (usize k = i; k < g_ctrs.len; k++)
            if (!g_ctrs.items[k].removed && g_ctrs.items[k].infra &&
                str_eq(g_ctrs.items[k].pod, pod))
                infra = g_ctrs.items[k].id;
        wcstr(w, "InfraId", infra);
        json_key(w, "Containers");
        json_begin_array(w);
        for (usize k = i; k < g_ctrs.len; k++) {
            Ctr *c = &g_ctrs.items[k];
            if (c->removed || !str_eq(c->pod, pod)) continue;
            json_begin_object(w);
            wcstr(w, "Id", c->id);
            json_key(w, "Names");
            json_write_str(w, c->name);
            wcstr(w, "Status", k_state_names[c->state]);
            json_end_object(w);
        }
        json_end_array(w);
        json_end_object(w);
    }
    json_end_array(w);
}

static void handle(Conn *conn, Str method, Str target) {
    usize q = str_find_char(target, '?');
    Str path = q == STR_NPOS ? target : str_sub(target, 0, q);
    Str query = q == STR_NPOS ? S("") : str_sub(target, q + 1, target.len);
    // /v1.41/containers/json -> /containers/json
    if (path.len > 2 && path.ptr[0] == '/' && path.ptr[1] == 'v' && path.ptr[2] >= '0' &&
        path.ptr[2] <= '9') {
        usize slash = str_find_char(str_sub(path, 1, path.len), '/');
        path = slash == STR_NPOS ? S("/") : str_sub(path, slash + 1, path.len);
    }
    bool cut = g_cut && str_starts_with(path, str_from_cstr(g_cut));
    bool get = str_eq(method, S("GET")) || str_eq(method, S("HEAD"));
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    if (get && str_eq(path, S("/_ping"))) {
        reply(conn, 200, "text/plain; charset=utf-8", S("OK"), cut);
    } else if (get && str_eq(path, S("/version")) && g_podman) {
        json_begin_object(&w);
        json_key(&w, "Platform");
        json_begin_object(&w);
        wcstr(&w, "Name", "linux/arm64/fedora-40");
        json_end_object(&w);
        json_key(&w, "Components");
        json_begin_array(&w);
        json_begin_object(&w);
        wcstr(&w, "Name", "Podman Engine");
        wcstr(&w, "Version", "5.2.0-fake");
        json_end_object(&w);
        json_end_array(&w);
        wcstr(&w, "Version", "5.2.0-fake");
        wcstr(&w, "ApiVersion", "1.41");
        wcstr(&w, "MinAPIVersion", "1.24");
        wcstr(&w, "Os", "linux");
        wcstr(&w, "Arch", "arm64");
        json_end_object(&w);
        reply_json(conn, 200, &b, cut);
    } else if (get && str_eq(path, S("/libpod/pods/json")) && g_podman) {
        write_pods(&w);
        reply_json(conn, 200, &b, cut);
    } else if (get && str_eq(path, S("/version"))) {
        json_begin_object(&w);
        json_key(&w, "Platform");
        json_begin_object(&w);
        wcstr(&w, "Name", "Docker Engine - Community");
        json_end_object(&w);
        wcstr(&w, "Version", "27.3.1-fake");
        wcstr(&w, "ApiVersion", g_api);
        wcstr(&w, "MinAPIVersion", "1.24");
        wcstr(&w, "GitCommit", "41ca978");
        wcstr(&w, "GoVersion", "go1.22.7");
        wcstr(&w, "Os", "linux");
        wcstr(&w, "Arch", "arm64");
        wcstr(&w, "KernelVersion", "6.10.14-linuxkit");
        wcstr(&w, "BuildTime", "2024-09-20T11:41:11.000000000+00:00");
        json_end_object(&w);
        reply_json(conn, 200, &b, cut);
    } else if (get && str_eq(path, S("/containers/json"))) {
        bool all = truthy(query_value(query, "all"));
        json_begin_array(&w);
        for (usize i = 0; i < g_ctrs.len; i++) {
            Ctr *c = &g_ctrs.items[i];
            if (c->removed || (!all && c->state != ST_RUNNING)) continue;
            write_list_item(&w, c);
        }
        json_end_array(&w);
        reply_json(conn, 200, &b, cut);
    } else if (get && str_eq(path, S("/events"))) {
        open_events(conn, query);
    } else if (str_starts_with(path, S("/containers/"))) {
        Str rest = str_sub(path, 12, path.len);
        usize slash = str_find_char(rest, '/');
        Str key = slash == STR_NPOS ? rest : str_sub(rest, 0, slash);
        Str sub = slash == STR_NPOS ? S("") : str_sub(rest, slash + 1, rest.len);
        Ctr *c = find_ctr(key);
        bool known =
            (get &&
             (str_eq(sub, S("json")) || str_eq(sub, S("stats")) || str_eq(sub, S("logs")))) ||
            (str_eq(method, S("POST")) &&
             (str_eq(sub, S("start")) || str_eq(sub, S("stop")) || str_eq(sub, S("restart")))) ||
            (str_eq(method, S("DELETE")) && !sub.len);
        if (!known) {
            reply_message(conn, 404, S("page not found"), cut);
        } else if (!c) {
            reply_message(conn, 404, str_fmt(g_arena, "No such container: %.*s", STR_ARG(key)),
                          cut);
        } else if (str_eq(sub, S("json"))) {
            write_inspect(&w, c);
            reply_json(conn, 200, &b, cut);
        } else if (str_eq(sub, S("stats"))) {
            write_stats(&w, c);
            reply_json(conn, 200, &b, cut);
        } else if (str_eq(sub, S("logs"))) {
            serve_logs(conn, c, query, cut);
        } else if (str_eq(method, S("POST"))) {
            action(conn, c, sub, cut);
        } else {
            bool up = c->state == ST_RUNNING || c->state == ST_RESTARTING || c->state == ST_PAUSED;
            if (up && !truthy(query_value(query, "force"))) {
                reply_message(conn, 409,
                              str_fmt(g_arena,
                                      "cannot remove container \"/%.*s\": container is running: "
                                      "stop the container before removing or force remove",
                                      STR_ARG(c->name)),
                              cut);
            } else {
                if (up) {
                    c->state = ST_EXITED;
                    emit_event(c, "die");
                }
                emit_event(c, "destroy");
                c->removed = true;
                reply(conn, 204, "", S(""), cut);
            }
        }
    } else {
        reply_message(conn, 404, S("page not found"), cut);
    }
    array_free(&b);
}

static void close_conn(int i) {
    Conn *c = g_conns[i];
    if (!c) return;
    close(c->fd);
    array_free(&c->in);
    array_free(&c->out);
    array_free(&c->held);
    free(c);
    g_conns[i] = NULL;
}

static void close_all(void) {
    for (int i = 0; i < MAX_CONNS; i++) close_conn(i);
}

// Handles the complete requests in a connection's input. False when the connection is to go.
static bool take_requests(int index) {
    Conn *conn = g_conns[index];
    while (!conn->busy && !conn->events && !conn->close_after) {
        Str in = {(const char *)conn->in.items, conn->in.len};
        usize end = str_find(in, S("\r\n\r\n"));
        if (end == STR_NPOS) return in.len < MAX_HEAD;
        Str head = str_sub(in, 0, end);
        usize body = 0;
        bool close_wanted = false;
        usize line_end = str_find(head, S("\r\n"));
        Str request = str_sub(head, 0, line_end == STR_NPOS ? head.len : line_end);
        Str rest = line_end == STR_NPOS ? S("") : str_sub(head, line_end + 2, head.len);
        while (rest.len) {
            usize e = str_find(rest, S("\r\n"));
            Str h = str_sub(rest, 0, e == STR_NPOS ? rest.len : e);
            rest = e == STR_NPOS ? S("") : str_sub(rest, e + 2, rest.len);
            usize colon = str_find_char(h, ':');
            if (colon == STR_NPOS) continue;
            Str name = str_sub(h, 0, colon), value = str_trim(str_sub(h, colon + 1, h.len));
            char lower[32] = "";
            for (usize i = 0; i < name.len && i < sizeof lower - 1; i++)
                lower[i] = (char)(name.ptr[i] | 0x20);
            if (!strcmp(lower, "content-length"))
                body = (usize)strtoull(str_cstr(g_arena, value), NULL, 10);
            if (!strcmp(lower, "connection") && (value.len == 5) &&
                !strncasecmp(value.ptr, "close", 5))
                close_wanted = true;
        }
        if (body > MB(1)) return false;
        if (in.len < end + 4 + body) return true;
        usize sp1 = str_find_char(request, ' ');
        Str method = sp1 == STR_NPOS ? request : str_sub(request, 0, sp1);
        Str after = sp1 == STR_NPOS ? S("") : str_sub(request, sp1 + 1, request.len);
        usize sp2 = str_find_char(after, ' ');
        Str target = sp2 == STR_NPOS ? after : str_sub(after, 0, sp2);
        Str version = sp2 == STR_NPOS ? S("") : str_sub(after, sp2 + 1, after.len);
        if (str_eq(version, S("HTTP/1.0"))) close_wanted = true;
        if (getenv("FAKE_DOCKER_VERBOSE"))
            fprintf(stderr, "fake_docker: %.*s %.*s\n", STR_ARG(method), STR_ARG(target));
        g_requests++;
        if (g_hangup_after && g_requests == g_hangup_after) {
            close_all();
            return true; // the connection is gone already
        }
        conn->close_after = close_wanted;
        ArenaMark mark = arena_mark(g_arena);
        handle(conn, method, target);
        // An events stream goes on whatever the client said: Docker keeps it open until the
        // client leaves, Connection: close only means nothing follows it.
        if (conn->events) conn->close_after = false;
        arena_reset_to(mark);
        usize used = end + 4 + body;
        memmove(conn->in.items, conn->in.items + used, conn->in.len - used);
        conn->in.len -= used;
    }
    return true;
}

static int listen_unix(const char *path) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    if (strlen(path) >= sizeof addr.sun_path) {
        fprintf(stderr, "fake_docker: the socket path is longer than %zu bytes: %s\n",
                sizeof addr.sun_path - 1, path);
        return -1;
    }
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(fd, 64) != 0) {
        fprintf(stderr, "fake_docker: cannot listen on %s: %s\n", path, strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

static void on_signal(int sig) {
    UNUSED(sig);
    g_quit = 1;
}

static void fire_scheduled(void) {
    u64 elapsed_ms = (os_now_ns() - g_start_mono) / 1000000;
    for (usize i = 0; i < g_scheduled.len; i++) {
        Scheduled *s = &g_scheduled.items[i];
        if (s->done || elapsed_ms < s->after_ms) continue;
        s->done = true;
        Ctr *c = find_ctr(s->container);
        if (c) apply_event(c, s->action);
    }
}

static int serve(int argc, char **argv) {
    const char *socket_path = NULL, *scenario = NULL, *count_file = NULL;
    // Every option takes a value.
    for (int i = 1; i < argc; i += 2) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!v) {
            fprintf(stderr, "fake_docker: %s needs a value\n", a);
            return 2;
        }
        if (!strcmp(a, "--socket"))
            socket_path = v;
        else if (!strcmp(a, "--scenario"))
            scenario = v;
        else if (!strcmp(a, "--api"))
            g_api = v;
        else if (!strcmp(a, "--hangup-events"))
            g_hangup_events_ms = strtoull(v, NULL, 10);
        else if (!strcmp(a, "--cut"))
            g_cut = v;
        else if (!strcmp(a, "--hangup-after"))
            g_hangup_after = strtoull(v, NULL, 10);
        else if (!strcmp(a, "--delay-ms"))
            g_delay_ms = strtoull(v, NULL, 10);
        else if (!strcmp(a, "--count-file"))
            count_file = v;
        else if (!strcmp(a, "--engine"))
            g_podman = !strcmp(v, "podman");
        else {
            fprintf(stderr, "fake_docker: unknown option %s\n", a);
            return 2;
        }
    }
    if (!socket_path || !scenario) {
        fprintf(stderr, "usage: fake_docker --socket PATH --scenario FILE [--api VERSION] "
                        "[--hangup-events MS] [--cut PREFIX] [--hangup-after N] [--delay-ms N] "
                        "[--count-file PATH]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    g_arena = arena_new(MB(1));
    g_start_mono = os_now_ns();
    g_start_wall = wall_ns() / 1000000000;
    if (!load_scenario(scenario)) return 1;
    int lfd = listen_unix(socket_path);
    if (lfd < 0) return 1;
    printf("ready\n");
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
            Conn *c = g_conns[i];
            if (!c) continue;
            fds[n] = (struct pollfd){c->fd, (short)(POLLIN | (c->out.len ? POLLOUT : 0)), 0};
            map[n++] = i;
        }
        int ready = poll(fds, n, 10);
        if (ready < 0 && errno != EINTR) break;
        for (nfds_t k = 0; ready > 0 && k < n; k++) {
            if (!fds[k].revents) continue;
            if (map[k] == -1) {
                for (;;) {
                    int fd = accept(lfd, NULL, NULL);
                    if (fd < 0) break;
                    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
                    int one = 1;
                    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
                    int slot = -1;
                    for (int i = 0; i < MAX_CONNS && slot < 0; i++)
                        if (!g_conns[i]) slot = i;
                    if (slot < 0) {
                        close(fd);
                        continue;
                    }
                    g_conns[slot] = calloc(1, sizeof(Conn));
                    g_conns[slot]->fd = fd;
                }
            } else if (map[k] == -2) {
                char tmp[256];
                ssize_t got = read(0, tmp, sizeof tmp);
                if (got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN)) g_quit = 1;
            } else {
                int i = map[k];
                Conn *c = g_conns[i];
                if (!c) continue; // closed by --hangup-after meanwhile
                bool gone = false;
                if (fds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    u8 tmp[16384];
                    ssize_t got = read(c->fd, tmp, sizeof tmp);
                    if (got > 0) {
                        if (c->in.len < MAX_HEAD + MB(1)) array_append(&c->in, tmp, (usize)got);
                    } else if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
                        gone = true;
                    }
                }
                if (gone) close_conn(i);
            }
        }
        fire_scheduled();
        u64 now = os_now_ns();
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = g_conns[i];
            if (!c) continue;
            if (c->busy && now >= c->ready_ns) {
                array_append(&c->out, c->held.items, c->held.len);
                array_clear(&c->held);
                c->busy = false;
            }
            if (!take_requests(i)) {
                close_conn(i);
                continue;
            }
            c = g_conns[i];
            if (!c) continue;
            if (c->events && c->events_until_ns && now >= c->events_until_ns && !c->close_after) {
                put(&c->out, S("0\r\n\r\n"));
                c->close_after = true;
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
            if (c->close_after && !c->out.len && !c->busy) close_conn(i);
        }
    }
    close_all();
    close(lfd);
    unlink(socket_path);
    if (count_file) {
        char text[32];
        int len = snprintf(text, sizeof text, "%llu\n", (unsigned long long)g_requests);
        os_write_file(count_file, (Str){text, (usize)len});
    }
    for (usize i = 0; i < g_log.len; i++) free(g_log.items[i].line);
    array_free(&g_log);
    array_free(&g_ctrs);
    array_free(&g_scheduled);
    arena_free(g_arena);
    return 0;
}

// --- the command-line program ------------------------------------------------------------

static int cli_logs(int argc, char **argv) {
    bool follow = false, stamps = false;
    const char *tail = "all", *id = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--follow") || !strcmp(argv[i], "-f"))
            follow = true;
        else if (!strcmp(argv[i], "--timestamps") || !strcmp(argv[i], "-t"))
            stamps = true;
        else if (!strcmp(argv[i], "--tail") || !strcmp(argv[i], "-n"))
            tail = i + 1 < argc ? argv[++i] : "all";
        else if (argv[i][0] != '-')
            id = argv[i];
    }
    const char *host = getenv(g_podman ? "CONTAINER_HOST" : "DOCKER_HOST");
    if (!id || !host || strncmp(host, "unix://", 7) != 0) {
        fprintf(stderr, "fake docker: logs needs an id and a unix:// DOCKER_HOST\n");
        return 1;
    }
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    if (strlen(host + 7) >= sizeof addr.sun_path) return 1;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", host + 7);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr,
                "Cannot connect to the Docker daemon at %s. Is the docker daemon running?\n", host);
        return 1;
    }
    char request[1024];
    int len = snprintf(request, sizeof request,
                       "GET /v1.41/containers/%s/logs?stdout=1&stderr=1&timestamps=%d&tail=%s "
                       "HTTP/1.1\r\nHost: docker\r\nConnection: close\r\n\r\n",
                       id, stamps ? 1 : 0, tail);
    if (len <= 0 || write(fd, request, (usize)len) != len) return 1;
    ByteBuf in = {0};
    for (;;) {
        u8 tmp[8192];
        ssize_t got = read(fd, tmp, sizeof tmp);
        if (got <= 0) break;
        array_append(&in, tmp, (usize)got);
    }
    close(fd);
    Str all = {(const char *)in.items, in.len};
    usize end = str_find(all, S("\r\n\r\n"));
    int status = all.len > 12 ? atoi((const char *)in.items + 9) : 0;
    Str body = end == STR_NPOS ? S("") : str_sub(all, end + 4, all.len);
    if (status != 200) {
        fprintf(stderr, "Error response from daemon: %.*s\n", STR_ARG(str_trim(body)));
        array_free(&in);
        return 1;
    }
    fwrite(body.ptr, 1, body.len, stdout);
    fflush(stdout);
    array_free(&in);
    while (follow) sleep(60);
    return 0;
}

static int cli_exec(int argc, char **argv) {
    const char *id = NULL;
    for (int i = 2; i < argc && !id; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-e") || !strcmp(a, "-u") || !strcmp(a, "-w") || !strcmp(a, "--env") ||
            !strcmp(a, "--user") || !strcmp(a, "--workdir"))
            i++;
        else if (a[0] != '-')
            id = a;
    }
    printf("fake shell in %s\n$ ", id ? id : "?");
    fflush(stdout);
    char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        fputs(line, stdout);
        if (!strchr(line, '\n')) putchar('\n');
        printf("$ ");
        fflush(stdout);
    }
    return 0;
}

static int cli_machine_inspect(void) {
    const char *m = getenv("FAKE_PODMAN_MACHINE");
    if (!m || !strchr(m, ':')) {
        fprintf(stderr, "Error: podman-machine-default: VM does not exist\n");
        return 125;
    }
    bool running = !strncmp(m, "running:", 8);
    const char *name = strchr(m, ':') + 1;
    const char *colon = running ? strchr(name, ':') : NULL;
    int name_len = colon ? (int)(colon - name) : (int)strlen(name);
    printf("[{\"Name\": \"%.*s\", \"State\": \"%s\", \"ConnectionInfo\": {\"PodmanSocket\": "
           "{\"Path\": \"%s\"}, \"PodmanPipe\": null}}]\n",
           name_len, name, running ? "running" : "stopped", colon ? colon + 1 : "");
    return 0;
}

static int cli_system_service(int argc, char **argv) {
    const char *address = argc >= 5 ? argv[4] : "";
    const char *scenario = getenv("FAKE_PODMAN_SCENARIO");
    if (scenario && !scenario[0]) return 3; // a service that ends saying nothing
    if (strncmp(address, "unix://", 7) != 0 || !scenario) {
        fprintf(stderr, "Error: fake podman: system service needs unix://PATH and "
                        "FAKE_PODMAN_SCENARIO\n");
        return 125;
    }
    // For a test that the service is gone once Wye lets it go.
    const char *pid_file = getenv("FAKE_PODMAN_PID");
    if (pid_file) {
        FILE *f = fopen(pid_file, "w");
        if (f) {
            fprintf(f, "%d\n", (int)getpid());
            fclose(f);
        }
    }
    char *args[] = {
        argv[0],  "--socket", (char *)address + 7, "--scenario", (char *)scenario, "--engine",
        "podman", NULL};
    return serve(7, args);
}

static int cli(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "logs")) return cli_logs(argc, argv);
    if (argc >= 2 && !strcmp(argv[1], "exec")) return cli_exec(argc, argv);
    if (g_podman && argc >= 3 && !strcmp(argv[1], "machine") && !strcmp(argv[2], "inspect"))
        return cli_machine_inspect();
    if (g_podman && argc >= 3 && !strcmp(argv[1], "system") && !strcmp(argv[2], "service"))
        return cli_system_service(argc, argv);
    bool compose = argc >= 2 && !strcmp(argv[1], "compose");
    const char *who = g_podman ? "podman" : "docker";
    if (compose)
        fputs(who, stdout);
    else
        printf("fake %s:", who);
    for (int i = 1; i < argc; i++) printf(" %s", argv[i]);
    printf("\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *slash = strrchr(argv[0], '/');
    const char *name = slash ? slash + 1 : argv[0];
    if (!strcmp(name, "docker")) return cli(argc, argv);
    if (!strcmp(name, "podman")) {
        g_podman = true;
        return cli(argc, argv);
    }
    return serve(argc, argv);
}
