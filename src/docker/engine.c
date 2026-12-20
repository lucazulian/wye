#include "docker/engine.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "net/http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EVENTS_PATH DOCKER_API_PREFIX "/events?filters=%7B%22type%22%3A%5B%22container%22%5D%7D"
#define EVENT_LINE_MAX KB(64)
#define EVENT_DEDUP 16
#define MS (1000000ull)

typedef enum CallKind {
    CALL_PING,
    CALL_VERSION,
    CALL_LIST,
    CALL_PODS,
    CALL_INSPECT,
    CALL_STATS,
    CALL_ACTION,
} CallKind;

typedef struct Call {
    CallKind kind;
    HttpCall *http;
    ByteBuf body;
    u64 serial;
    DockerAction action;
    char id[80];
} Call;

typedef struct PendingAction {
    DockerAction action;
    char id[80];
} PendingAction;

typedef struct VisibleId {
    char id[80];
} VisibleId;

typedef struct SeenEvent {
    char id[80];
    char action[48];
} SeenEvent;

struct DockerEngine {
    char socket[1024];
    bool pods; // Podman: GET /libpod/pods/json after every list
    bool stats;
    u32 stats_interval_ms;
    u32 events_idle_ms, retry_min_ms, retry_max_ms;
    void (*wake)(void *user);
    void *user;

    DockerEngineState state;
    char error[512];
    DockerVersion version;
    bool has_version;
    Arena *version_arena;
    DockerMachine machine;

    Array(Call *) calls; // in flight, the events stream not among them
    Array(PendingAction) actions;
    Array(DockerNotice) notices;
    Array(VisibleId) visible; // sorted
    u64 serial;
    u64 requests;
    u32 peak;

    bool list_pending;
    bool pods_pending;
    bool pods_failed; // said once, until they are read again
    u64 next_list_ns;
    u64 retry_ns; // FAILED: when to connect again
    u32 retry_ms; // the delay after the next failure
    u64 next_stats_ns;

    // The events stream.
    HttpCall *events;
    bool events_open; // a 200 came back on it
    u64 events_retry_ns;
    u32 events_retry_ms;
    ByteBuf event_line;
    bool event_skip; // a line too long: dropped up to its end
    i64 last_nano;   // timeNano of the latest event applied
    i64 date_since;  // the daemon's clock when the first stream opened, seconds
    SeenEvent seen[EVENT_DEDUP];
    u32 seen_count; // events applied at last_nano
    bool changed;   // during a poll
};

const char *docker_action_name(DockerAction a) {
    switch (a) {
    case DOCKER_ACT_START:
        return "start";
    case DOCKER_ACT_STOP:
        return "stop";
    case DOCKER_ACT_RESTART:
        return "restart";
    case DOCKER_ACT_REMOVE:
        return "remove";
    }
    return "?";
}

static void no_wake(void *user) {
    UNUSED(user);
}

// Ids and names go into paths: only what Docker itself allows in them.
static bool valid_id(Str id) {
    if (id.len == 0 || id.len >= 80) return false;
    for (usize i = 0; i < id.len; i++) {
        char c = id.ptr[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return id.ptr[0] != '.';
}

static void copy_id(char *dst, Str id) {
    usize n = MIN(id.len, 79);
    memcpy(dst, id.ptr, n);
    dst[n] = 0;
}

static HttpCall *start_http(DockerEngine *e, const char *method, const char *path, u64 limit,
                            u32 idle_ms) {
    char url[512];
    snprintf(url, sizeof url, "http://docker%s", path);
    HttpRequest req = {
        .method = method,
        .url = str_from_cstr(url),
        .body_limit = limit,
        .idle_timeout_ms = idle_ms,
        .unix_socket = e->socket,
    };
    e->requests++;
    return http_start(&req, e->wake, e->user);
}

static Call *start_call(DockerEngine *e, CallKind kind, const char *method, const char *path,
                        u64 limit) {
    Call *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->kind = kind;
    c->serial = ++e->serial;
    // Ordinary replies come at once; a daemon that stays silent for 30 s is not answering.
    c->http = start_http(e, method, path, limit, 30000);
    array_push(&e->calls, c);
    if (e->calls.len > e->peak) e->peak = (u32)e->calls.len;
    return c;
}

static void call_free(Call *c) {
    http_free(c->http);
    array_free(&c->body);
    free(c);
}

static void stop_events(DockerEngine *e) {
    http_free(e->events);
    e->events = NULL;
    e->events_open = false;
    array_clear(&e->event_line);
    e->event_skip = false;
}

static void notify(DockerEngine *e, int kind, DockerAction action, bool ok, const char *id,
                   Str message) {
    DockerNotice n = {.kind = kind, .action = action, .ok = ok};
    snprintf(n.id, sizeof n.id, "%s", id ? id : "");
    snprintf(n.message, sizeof n.message, "%.*s", (int)MIN(message.len, sizeof n.message - 1),
             message.ptr);
    array_push(&e->notices, n);
}

// Stops everything in flight. Actions that were waiting fail with `why`.
static void stop_all(DockerEngine *e, const char *why) {
    for (usize i = 0; i < e->calls.len; i++) {
        Call *c = e->calls.items[i];
        if (c->kind == CALL_ACTION)
            notify(e, DOCKER_NOTICE_ACTION, c->action, false, c->id, str_from_cstr(why));
        if (c->kind == CALL_STATS) {
            DockerEntry *en = docker_machine_find(&e->machine, str_from_cstr(c->id));
            if (en) en->stats_busy = false;
        }
        call_free(c);
    }
    array_clear(&e->calls);
    for (usize i = 0; i < e->actions.len; i++)
        notify(e, DOCKER_NOTICE_ACTION, e->actions.items[i].action, false, e->actions.items[i].id,
               str_from_cstr(why));
    array_clear(&e->actions);
    stop_events(e);
}

// What a failed connection means, in words a person can act on.
static void connection_message(DockerEngine *e, const char *err, char *out, usize cap) {
    if (strstr(err, "Connection refused") || strstr(err, "No such file")) {
        snprintf(out, cap, "Docker does not seem to be running: nothing answers on %s (%s)",
                 e->socket, err);
    } else if (strstr(err, "Permission denied") || strstr(err, "permission denied")) {
        snprintf(out, cap,
                 "permission denied on the socket %s; on Linux the user must be in the docker "
                 "group",
                 e->socket);
    } else {
        snprintf(out, cap, "Docker did not answer on %s: %s", e->socket, err);
    }
}

static void fail(DockerEngine *e, const char *message) {
    stop_all(e, message);
    e->state = DOCKER_FAILED;
    snprintf(e->error, sizeof e->error, "%s", message);
    e->changed = true;
}

static void fail_at(DockerEngine *e, const char *message, u64 now_ns) {
    fail(e, message);
    e->retry_ns = now_ns + (u64)e->retry_ms * MS;
    e->retry_ms = MIN(e->retry_ms * 2, e->retry_max_ms);
}

static void start_connect(DockerEngine *e) {
    e->state = DOCKER_CONNECTING;
    start_call(e, CALL_PING, "GET", "/_ping", KB(4));
}

DockerEngine *docker_engine_new(const DockerEngineOptions *o, void (*wake)(void *user),
                                void *user) {
    DockerEngine *e = calloc(1, sizeof *e);
    ASSERT(e);
    snprintf(e->socket, sizeof e->socket, "%s", o->socket ? o->socket : "");
    e->pods = o->pods;
    e->stats = o->stats;
    e->stats_interval_ms = CLAMP(o->stats_interval_ms ? o->stats_interval_ms : 2000,
                                 DOCKER_STATS_MIN_MS, DOCKER_STATS_MAX_MS);
    e->events_idle_ms = o->events_idle_ms;
    e->retry_min_ms = o->retry_min_ms ? o->retry_min_ms : 1000;
    e->retry_max_ms = MAX(o->retry_max_ms ? o->retry_max_ms : 30000, e->retry_min_ms);
    e->wake = wake ? wake : no_wake;
    e->user = user;
    e->retry_ms = e->retry_min_ms;
    e->events_retry_ms = e->retry_min_ms;
    e->version_arena = arena_new(KB(4));
    start_connect(e);
    return e;
}

void docker_engine_free(DockerEngine *e) {
    if (!e) return;
    // http_free joins each request's thread, so no wake can come after this.
    for (usize i = 0; i < e->calls.len; i++) call_free(e->calls.items[i]);
    array_free(&e->calls);
    stop_events(e);
    array_free(&e->event_line);
    array_free(&e->actions);
    array_free(&e->notices);
    array_free(&e->visible);
    docker_machine_free(&e->machine);
    arena_free(e->version_arena);
    free(e);
}

void docker_engine_set_stats(DockerEngine *e, bool on, u32 interval_ms) {
    e->stats = on;
    e->stats_interval_ms =
        CLAMP(interval_ms ? interval_ms : 2000, DOCKER_STATS_MIN_MS, DOCKER_STATS_MAX_MS);
    e->next_stats_ns = 0;
}

DockerEngineState docker_engine_state(const DockerEngine *e) {
    return e->state;
}

const char *docker_engine_error(const DockerEngine *e) {
    return e->error;
}

const DockerVersion *docker_engine_version(const DockerEngine *e) {
    return e->has_version ? &e->version : NULL;
}

DockerMachine *docker_engine_machine(DockerEngine *e) {
    return &e->machine;
}

static int by_visible(const void *a, const void *b) {
    return strcmp(((const VisibleId *)a)->id, ((const VisibleId *)b)->id);
}

void docker_engine_set_visible(DockerEngine *e, const Str *ids, u32 count) {
    array_clear(&e->visible);
    for (u32 i = 0; i < count; i++) {
        VisibleId v;
        copy_id(v.id, ids[i]);
        array_push(&e->visible, v);
    }
    if (e->visible.len)
        qsort(e->visible.items, e->visible.len, sizeof *e->visible.items, by_visible);
    e->next_stats_ns = 0;
}

static bool is_visible(const DockerEngine *e, Str id) {
    if (id.len >= 80) return false;
    VisibleId key;
    copy_id(key.id, id);
    return e->visible.len &&
           bsearch(&key, e->visible.items, e->visible.len, sizeof key, by_visible) != NULL;
}

void docker_engine_refresh(DockerEngine *e) {
    e->list_pending = true;
}

void docker_engine_action(DockerEngine *e, DockerAction action, Str id) {
    if (!valid_id(id)) {
        char shown[80];
        copy_id(shown, id);
        notify(e, DOCKER_NOTICE_ACTION, action, false, shown, S("not a container id"));
        return;
    }
    if (e->state != DOCKER_READY) {
        char shown[80];
        copy_id(shown, id);
        notify(e, DOCKER_NOTICE_ACTION, action, false, shown, S("Docker is not connected"));
        return;
    }
    PendingAction p = {.action = action};
    copy_id(p.id, id);
    array_push(&e->actions, p);
}

bool docker_engine_notice(DockerEngine *e, DockerNotice *out) {
    if (e->notices.len == 0) return false;
    *out = e->notices.items[0];
    array_remove(&e->notices, 0);
    return true;
}

bool docker_engine_listening(const DockerEngine *e) {
    return e->events && e->events_open;
}

u64 docker_engine_requests(const DockerEngine *e) {
    return e->requests;
}

u32 docker_engine_peak_in_flight(const DockerEngine *e) {
    return e->peak;
}

bool docker_engine_busy(const DockerEngine *e) {
    if (e->state == DOCKER_CONNECTING) return true;
    if (e->state != DOCKER_READY) return false;
    if (e->list_pending || e->pods_pending || e->calls.len) return true;
    for (usize i = 0; i < e->machine.entries.len; i++)
        if (e->machine.entries.items[i]->inspect_wanted) return true;
    return false;
}

// --- events -----------------------------------------------------------------------------------

static void open_events(DockerEngine *e) {
    char path[256];
    i64 since_nano = e->last_nano;
    if (since_nano > 0) {
        snprintf(path, sizeof path, "%s&since=%lld.%09lld", EVENTS_PATH,
                 (long long)(since_nano / 1000000000), (long long)(since_nano % 1000000000));
    } else if (e->date_since > 0) {
        snprintf(path, sizeof path, "%s&since=%lld", EVENTS_PATH, (long long)e->date_since);
    } else {
        snprintf(path, sizeof path, "%s", EVENTS_PATH);
    }
    // The stream is silent while nothing happens: no limit on its whole length.
    e->events = start_http(e, "GET", path, UINT64_MAX >> 1, e->events_idle_ms);
    e->events_open = false;
    array_clear(&e->event_line);
    e->event_skip = false;
}

// "Mon, 09 Dec 2024 10:00:00 GMT" into seconds since 1970; 0 when it is not that.
static i64 parse_http_date(Str s) {
    static const char *const k_months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char buf[64];
    if (s.len >= sizeof buf) return 0;
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = 0;
    char wday[4], mon[4];
    int d, y, h, mi, se;
    if (sscanf(buf, "%3s, %d %3s %d %d:%d:%d", wday, &d, mon, &y, &h, &mi, &se) != 7) return 0;
    int m = -1;
    for (int i = 0; i < 12; i++)
        if (!strcmp(mon, k_months[i])) m = i + 1;
    if (m < 0 || d < 1 || d > 31 || y < 1970 || y > 9999 || h > 23 || mi > 59 || se > 60) return 0;
    // Days from the civil date (Howard Hinnant's algorithm).
    i64 yy = y - (m <= 2);
    i64 era = yy / 400;
    i64 yoe = yy - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + se;
}

static void apply_event_line(DockerEngine *e, Str line, u64 now_ns) {
    line = str_trim(line);
    if (line.len == 0) return;
    ArenaMark scratch = scratch_begin(NULL);
    DockerEvent ev;
    if (docker_decode_event(scratch.arena, line, &ev, NULL)) {
        // since= is inclusive: what was applied at the latest time comes again on a reopen.
        bool dup = false;
        if (ev.time_nano && ev.time_nano < e->last_nano) dup = true;
        if (ev.time_nano && ev.time_nano == e->last_nano) {
            for (u32 i = 0; i < e->seen_count && !dup; i++)
                dup = str_eq(str_from_cstr(e->seen[i].id), str_sub(ev.id, 0, 79)) &&
                      str_eq(str_from_cstr(e->seen[i].action), str_sub(ev.action, 0, 47));
        }
        if (!dup) {
            if (ev.time_nano > e->last_nano) {
                e->last_nano = ev.time_nano;
                e->seen_count = 0;
            }
            if (ev.time_nano == e->last_nano && e->seen_count < EVENT_DEDUP) {
                SeenEvent *s = &e->seen[e->seen_count++];
                copy_id(s->id, ev.id);
                usize n = MIN(ev.action.len, sizeof s->action - 1);
                memcpy(s->action, ev.action.ptr, n);
                s->action[n] = 0;
            }
            u64 gen = e->machine.generation;
            if (docker_machine_event(&e->machine, &ev, now_ns)) e->list_pending = true;
            if (gen != e->machine.generation) e->changed = true;
            e->changed = true;
        }
    }
    scratch_end(scratch);
}

typedef struct EventSink {
    DockerEngine *e;
    u64 now_ns;
} EventSink;

static void on_event_bytes(void *user, Str bytes) {
    EventSink *sink = user;
    DockerEngine *e = sink->e;
    while (bytes.len) {
        usize nl = str_find_char(bytes, '\n');
        Str part = nl == STR_NPOS ? bytes : str_sub(bytes, 0, nl);
        if (!e->event_skip) {
            if (e->event_line.len + part.len > EVENT_LINE_MAX) {
                e->event_skip = true;
                array_clear(&e->event_line);
            } else {
                array_append(&e->event_line, (const u8 *)part.ptr, part.len);
            }
        }
        if (nl == STR_NPOS) break;
        if (!e->event_skip)
            apply_event_line(e, (Str){(const char *)e->event_line.items, e->event_line.len},
                             sink->now_ns);
        array_clear(&e->event_line);
        e->event_skip = false;
        bytes = str_sub(bytes, nl + 1, bytes.len);
    }
}

static void poll_events(DockerEngine *e, u64 now_ns) {
    if (!e->events) return;
    EventSink sink = {e, now_ns};
    bool going = http_poll(e->events, on_event_bytes, &sink);
    int status = http_status(e->events);
    if (status && !e->events_open) {
        if (status == 200) {
            e->events_open = true;
            e->events_retry_ms = e->retry_min_ms;
            e->changed = true;
            Str date;
            if (!e->date_since && http_header(e->events, "Date", &date))
                e->date_since = parse_http_date(str_trim(date));
        } else {
            going = false;
        }
    }
    if (going) return;
    const char *err = http_error(e->events);
    bool idle = err && strstr(err, "no answer for");
    bool was_open = e->events_open;
    stop_events(e);
    e->changed = true;
    if (idle && was_open) {
        // Silence is not a failure: open it again at once, from the last event.
        e->events_retry_ns = now_ns;
    } else {
        e->events_retry_ns = now_ns + (u64)e->events_retry_ms * MS;
        e->events_retry_ms = MIN(e->events_retry_ms * 2, e->retry_max_ms);
        // What happened while it was closed comes with since=; the list covers the rest.
        e->list_pending = true;
    }
}

// --- replies ------------------------------------------------------------------------------------

static void on_body(void *user, Str bytes) {
    Call *c = user;
    array_append(&c->body, (const u8 *)bytes.ptr, bytes.len);
}

static Str body_str(const Call *c) {
    return (Str){(const char *)c->body.items, c->body.len};
}

// A request that is over, whole or not. It may fail the engine, which stops everything.
static void handle_reply(DockerEngine *e, Call *c, u64 now_ns) {
    int status = http_status(c->http);
    const char *err = http_error(c->http);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char message[512];
    // Nothing came back at all: the daemon is not there (or went away).
    if (err && status == 0) {
        connection_message(e, err, message, sizeof message);
        if (c->kind == CALL_ACTION)
            notify(e, DOCKER_NOTICE_ACTION, c->action, false, c->id, str_from_cstr(message));
        if (c->kind == CALL_STATS) {
            DockerEntry *en = docker_machine_find(&e->machine, str_from_cstr(c->id));
            if (en) en->stats_busy = false;
        }
        call_free(c);
        fail_at(e, message, now_ns);
        scratch_end(scratch);
        return;
    }
    Str body = body_str(c);
    Str id = str_from_cstr(c->id);
    switch (c->kind) {
    case CALL_PING:
        if (!err && status == 200) {
            start_call(e, CALL_VERSION, "GET", "/version", KB(64));
        } else {
            snprintf(message, sizeof message, "Docker did not answer the ping on %s: %s", e->socket,
                     err ? err : str_cstr(a, docker_error_message(a, body)));
            fail_at(e, message, now_ns);
        }
        break;
    case CALL_VERSION: {
        DockerVersion v;
        Str why = {0};
        arena_clear(e->version_arena);
        if (err || status != 200 || !docker_decode_version(e->version_arena, body, &v, &why)) {
            snprintf(message, sizeof message, "Docker's version could not be read: %s",
                     err             ? err
                     : status != 200 ? "error reply"
                                     : str_cstr(a, why));
            fail_at(e, message, now_ns);
            break;
        }
        e->version = v;
        e->has_version = true;
        if (!docker_api_supported(&v)) {
            snprintf(message, sizeof message,
                     "Docker %.*s speaks API %.*s; Wye needs %d.%d or newer (Docker 20.10)",
                     STR_ARG(v.version), STR_ARG(v.api_version), DOCKER_API_MAJOR,
                     DOCKER_API_MINOR);
            fail(e, message);
            e->state = DOCKER_TOO_OLD;
            break;
        }
        e->state = DOCKER_READY;
        e->error[0] = 0;
        e->retry_ms = e->retry_min_ms;
        e->events_retry_ms = e->retry_min_ms;
        e->events_retry_ns = now_ns;
        e->list_pending = true;
        e->changed = true;
        break;
    }
    case CALL_LIST: {
        DockerContainer *list;
        u32 count;
        Str why = {0};
        e->next_list_ns = now_ns + (u64)DOCKER_LIST_INTERVAL_MS * MS;
        if (err || status != 200 || !docker_decode_list(a, body, &list, &count, &why)) {
            // The machine stays as it was; the list is asked again soon.
            snprintf(message, sizeof message, "the list of containers could not be read: %s",
                     err             ? err
                     : status != 200 ? str_cstr(a, docker_error_message(a, body))
                                     : str_cstr(a, why));
            notify(e, DOCKER_NOTICE_ERROR, DOCKER_ACT_START, false, "", str_from_cstr(message));
            e->next_list_ns = now_ns + (u64)e->retry_min_ms * MS;
            e->changed = true;
            break;
        }
        u64 gen = e->machine.generation;
        docker_machine_merge(&e->machine, list, count, now_ns);
        if (gen != e->machine.generation) e->changed = true;
        e->pods_pending = e->pods;
        break;
    }
    case CALL_PODS: {
        DockerPod *pods;
        u32 count;
        Str why = {0};
        if (err || status != 200 || !docker_decode_pods(a, body, &pods, &count, &why)) {
            // The containers keep the pods they had; the next list asks again.
            if (!e->pods_failed) {
                snprintf(message, sizeof message, "the pods could not be read: %s",
                         err             ? err
                         : status != 200 ? str_cstr(a, docker_error_message(a, body))
                                         : str_cstr(a, why));
                notify(e, DOCKER_NOTICE_ERROR, DOCKER_ACT_START, false, "", str_from_cstr(message));
                e->changed = true;
            }
            e->pods_failed = true;
            break;
        }
        e->pods_failed = false;
        u64 gen = e->machine.generation;
        docker_machine_set_pods(&e->machine, pods, count);
        if (gen != e->machine.generation) e->changed = true;
        break;
    }
    case CALL_INSPECT: {
        DockerEntry *en = docker_machine_find(&e->machine, id);
        DockerInspect in;
        if (!err && status == 200 && docker_decode_inspect(a, body, &in, NULL)) {
            // A reply for a container that is gone is dropped by the machine.
            u64 gen = e->machine.generation;
            docker_machine_set_inspect(&e->machine, &in);
            if (gen != e->machine.generation) e->changed = true;
        } else if (en && status == 404) {
            en->inspect_wanted = false; // gone: the next list drops it
        } else if (en) {
            en->inspect_wanted = false;
            notify(e, DOCKER_NOTICE_ERROR, DOCKER_ACT_START, false, c->id,
                   err ? str_from_cstr(err) : S("the inspect reply could not be read"));
        }
        break;
    }
    case CALL_STATS: {
        DockerEntry *en = docker_machine_find(&e->machine, id);
        if (!en) break;
        en->stats_busy = false;
        en->stats_due_ns = now_ns + (u64)e->stats_interval_ms * MS;
        DockerStats s;
        if (!err && status == 200 && docker_decode_stats(a, body, &s, NULL)) {
            docker_machine_add_stats(&e->machine, id, &s, now_ns);
            e->changed = true;
        }
        break;
    }
    case CALL_ACTION: {
        bool ok = !err && ((status >= 200 && status < 300) || status == 304);
        Str said = ok ? (Str){0} : err ? str_from_cstr(err) : docker_error_message(a, body);
        if (!ok && said.len == 0) said = str_fmt(a, "HTTP %d", status);
        notify(e, DOCKER_NOTICE_ACTION, c->action, ok, c->id, said);
        e->list_pending = true;
        e->changed = true;
        break;
    }
    }
    call_free(c);
    scratch_end(scratch);
}

// --- starting what is due ---------------------------------------------------------------------

static bool room(const DockerEngine *e) {
    return e->calls.len < DOCKER_MAX_IN_FLIGHT;
}

static bool call_for(const DockerEngine *e, CallKind kind, Str id) {
    for (usize i = 0; i < e->calls.len; i++) {
        const Call *c = e->calls.items[i];
        if (c->kind == kind && (id.len == 0 || str_eq(str_from_cstr(c->id), id))) return true;
    }
    return false;
}

static void start_due(DockerEngine *e, u64 now_ns) {
    if (e->state != DOCKER_READY) return;
    if (!e->events && now_ns >= e->events_retry_ns) open_events(e);
    if (now_ns >= e->next_list_ns) e->list_pending = true;
    if (e->list_pending && room(e) && !call_for(e, CALL_LIST, (Str){0})) {
        e->list_pending = false;
        start_call(e, CALL_LIST, "GET", DOCKER_API_PREFIX "/containers/json?all=1", MB(64));
    }
    if (e->pods_pending && room(e) && !call_for(e, CALL_PODS, (Str){0})) {
        e->pods_pending = false;
        start_call(e, CALL_PODS, "GET", PODMAN_API_PREFIX "/libpod/pods/json", MB(16));
    }
    char path[256];
    while (e->actions.len && room(e)) {
        PendingAction p = e->actions.items[0];
        array_remove(&e->actions, 0);
        const char *method = "POST";
        if (p.action == DOCKER_ACT_REMOVE) {
            method = "DELETE";
            snprintf(path, sizeof path, DOCKER_API_PREFIX "/containers/%s", p.id);
        } else {
            snprintf(path, sizeof path, DOCKER_API_PREFIX "/containers/%s/%s", p.id,
                     docker_action_name(p.action));
        }
        Call *c = start_call(e, CALL_ACTION, method, path, KB(64));
        c->action = p.action;
        memcpy(c->id, p.id, sizeof c->id);
    }
    DockerMachine *m = &e->machine;
    for (usize i = 0; i < m->entries.len && room(e); i++) {
        DockerEntry *en = m->entries.items[i];
        if (!en->inspect_wanted || !valid_id(en->c.id) || call_for(e, CALL_INSPECT, en->c.id))
            continue;
        snprintf(path, sizeof path, DOCKER_API_PREFIX "/containers/%.*s/json", STR_ARG(en->c.id));
        Call *c = start_call(e, CALL_INSPECT, "GET", path, MB(8));
        copy_id(c->id, en->c.id);
    }
    if (!e->stats || e->visible.len == 0 || now_ns < e->next_stats_ns) return;
    u64 next = UINT64_MAX;
    for (usize i = 0; i < m->entries.len; i++) {
        DockerEntry *en = m->entries.items[i];
        if (en->c.state != DOCKER_RUNNING || en->stats_busy || !valid_id(en->c.id) ||
            !is_visible(e, en->c.id))
            continue;
        if (en->stats_due_ns > now_ns || !room(e)) {
            next = MIN(next, MAX(en->stats_due_ns, now_ns + MS));
            continue;
        }
        snprintf(path, sizeof path,
                 DOCKER_API_PREFIX "/containers/%.*s/stats?stream=false&one-shot=true",
                 STR_ARG(en->c.id));
        Call *c = start_call(e, CALL_STATS, "GET", path, MB(1));
        copy_id(c->id, en->c.id);
        en->stats_busy = true;
    }
    // Nothing to look at before then, unless the visible set or the machine changes.
    e->next_stats_ns = next == UINT64_MAX ? now_ns + (u64)e->stats_interval_ms * MS : next;
    if (!room(e)) e->next_stats_ns = 0;
}

bool docker_engine_poll(DockerEngine *e, u64 now_ns) {
    e->changed = false;
    // Replies first; a reply may fail the engine, which empties the list.
    for (usize i = 0; i < e->calls.len;) {
        Call *c = e->calls.items[i];
        if (http_poll(c->http, on_body, c)) {
            i++;
            continue;
        }
        array_remove(&e->calls, i);
        e->changed = true;
        handle_reply(e, c, now_ns);
        if (e->state == DOCKER_FAILED || e->state == DOCKER_TOO_OLD) break;
    }
    if (e->state == DOCKER_READY) poll_events(e, now_ns);
    if (e->state == DOCKER_FAILED && now_ns >= e->retry_ns) {
        e->error[0] = 0;
        start_connect(e);
        e->changed = true;
    }
    // A stats round that found no room must look again as soon as a request ends.
    if (e->calls.len < DOCKER_MAX_IN_FLIGHT && e->next_stats_ns == 0) e->next_stats_ns = now_ns;
    start_due(e, now_ns);
    if (e->notices.len) e->changed = true;
    return e->changed;
}

u32 docker_engine_wait_ms(DockerEngine *e, u32 ms, u64 now_ns) {
    u64 due = UINT64_MAX;
    if (e->state == DOCKER_FAILED) due = e->retry_ns;
    if (e->state == DOCKER_READY) {
        due = MIN(due, e->next_list_ns);
        if (!e->events) due = MIN(due, e->events_retry_ns);
        // With every slot taken, the end of a request wakes the loop anyway.
        if (e->stats && e->visible.len && room(e)) due = MIN(due, e->next_stats_ns);
        if (e->list_pending || e->actions.len) due = now_ns;
    }
    if (due == UINT64_MAX) return ms;
    if (due <= now_ns) return 0;
    u64 wait = (due - now_ns + MS - 1) / MS;
    return wait < ms ? (u32)wait : ms;
}
