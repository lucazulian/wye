#include "docker/model.h"

#include "base/json.h"
#include "base/sha256.h"
#include "base/utf8.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_state_names[DOCKER_STATE_COUNT] = {
    [DOCKER_CREATED] = "created",   [DOCKER_RUNNING] = "running",
    [DOCKER_PAUSED] = "paused",     [DOCKER_RESTARTING] = "restarting",
    [DOCKER_REMOVING] = "removing", [DOCKER_EXITED] = "exited",
    [DOCKER_DEAD] = "dead",
};

DockerState docker_state_parse(Str text) {
    for (int i = 0; i < DOCKER_STATE_COUNT; i++)
        if (str_eq(text, str_from_cstr(k_state_names[i]))) return (DockerState)i;
    return DOCKER_EXITED;
}

const char *docker_state_name(DockerState s) {
    return (u32)s < DOCKER_STATE_COUNT ? k_state_names[s] : "exited";
}

bool docker_state_stopped(DockerState s) {
    return s == DOCKER_EXITED || s == DOCKER_DEAD || s == DOCKER_CREATED;
}

Str docker_clean(Arena *arena, Str text, usize max) {
    return utf8_clean_line(arena, text, max ? max : DOCKER_MAX_TEXT);
}

static void set_error(Arena *arena, Str *error, const char *fmt, ...) WYE_PRINTF(3, 4);
static void set_error(Arena *arena, Str *error, const char *fmt, ...) {
    if (!error) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    *error = str_dup(arena, str_from_cstr(buf));
}

static Str text_of(Arena *arena, const JsonValue *v, usize max) {
    if (!v || v->type != JSON_STRING) return (Str){"", 0};
    return docker_clean(arena, v->string, max);
}

static u64 num_u64(const JsonValue *v) {
    if (!v || v->type != JSON_NUMBER || !(v->number > 0)) return 0;
    if (v->number >= 18446744073709551615.0) return UINT64_MAX;
    return (u64)v->number;
}

static bool is_num(const JsonValue *v) {
    return v && v->type == JSON_NUMBER;
}

bool docker_argument_ok(Str word) {
    if (!word.len || word.ptr[0] == '-') return false;
    for (usize i = 0; i < word.len; i++)
        if ((u8)word.ptr[i] < 32 || word.ptr[i] == 127) return false;
    return true;
}

bool docker_label(const DockerContainer *c, const char *key, Str *value) {
    Str k = str_from_cstr(key);
    for (u32 i = 0; i < c->label_count; i++) {
        if (str_eq(c->labels[i].key, k)) {
            if (value) *value = c->labels[i].value;
            return true;
        }
    }
    return false;
}

static void decode_aliases(Arena *arena, const JsonValue *list, DockerNetwork *n) {
    if (!list || list->type != JSON_ARRAY) return;
    for (u32 i = 0; i < list->item_count && n->alias_count < DOCKER_MAX_ALIASES; i++) {
        if (list->items[i]->type != JSON_STRING) continue;
        n->aliases[n->alias_count++] = docker_clean(arena, list->items[i]->string, DOCKER_MAX_TEXT);
    }
}

static void decode_networks(Arena *arena, const JsonValue *obj, DockerNetwork **out, u32 *count) {
    *out = NULL;
    *count = 0;
    if (!obj || obj->type != JSON_OBJECT || obj->member_count == 0) return;
    u32 n = MIN(obj->member_count, DOCKER_MAX_NETWORKS);
    DockerNetwork *nets = arena_alloc_n(arena, DockerNetwork, n);
    u32 k = 0;
    for (u32 i = 0; i < obj->member_count && k < n; i++) {
        const JsonValue *v = obj->members[i].value;
        DockerNetwork *d = &nets[k++];
        d->name = docker_clean(arena, obj->members[i].key, DOCKER_MAX_TEXT);
        d->address = text_of(arena, json_get(v, "IPAddress"), DOCKER_MAX_TEXT);
        decode_aliases(arena, json_get(v, "Aliases"), d);
    }
    *out = nets;
    *count = k;
}

static bool decode_container(Arena *arena, const JsonValue *v, DockerContainer *c, Str *error,
                             u32 index) {
    memset(c, 0, sizeof *c);
    if (!v || v->type != JSON_OBJECT) {
        set_error(arena, error, "container %u is not an object", index);
        return false;
    }
    const JsonValue *id = json_get(v, "Id");
    if (!id || id->type != JSON_STRING || id->string.len == 0) {
        set_error(arena, error, "container %u has no Id", index);
        return false;
    }
    c->id = docker_clean(arena, id->string, DOCKER_MAX_TEXT);
    const JsonValue *names = json_get(v, "Names");
    Str name = {0};
    if (names && names->type == JSON_ARRAY && names->item_count > 0 &&
        names->items[0]->type == JSON_STRING)
        name = names->items[0]->string;
    if (name.len && name.ptr[0] == '/') name = str_sub(name, 1, name.len);
    c->name = docker_clean(arena, name.len ? name : str_sub(c->id, 0, 12), DOCKER_MAX_TEXT);
    c->image = text_of(arena, json_get(v, "Image"), DOCKER_MAX_TEXT);
    c->image_id = text_of(arena, json_get(v, "ImageID"), DOCKER_MAX_TEXT);
    c->command = text_of(arena, json_get(v, "Command"), DOCKER_MAX_VALUE);
    c->created = json_int(json_get(v, "Created"), 0);
    // Before API 1.41 State could be an object; anything not a string is taken as unknown.
    c->state = docker_state_parse(json_str(json_get(v, "State"), S("")));
    c->status = text_of(arena, json_get(v, "Status"), DOCKER_MAX_TEXT);

    const JsonValue *labels = json_get(v, "Labels");
    if (labels && labels->type == JSON_OBJECT && labels->member_count) {
        u32 n = MIN(labels->member_count, DOCKER_MAX_LABELS);
        c->labels = arena_alloc_n(arena, DockerLabel, n);
        for (u32 i = 0; i < labels->member_count && c->label_count < n; i++) {
            const JsonMember *m = &labels->members[i];
            if (m->value->type != JSON_STRING) continue;
            c->labels[c->label_count++] =
                (DockerLabel){docker_clean(arena, m->key, DOCKER_MAX_TEXT),
                              docker_clean(arena, m->value->string, DOCKER_MAX_TEXT)};
        }
    }
    const JsonValue *ports = json_get(v, "Ports");
    if (ports && ports->type == JSON_ARRAY && ports->item_count) {
        u32 n = MIN(ports->item_count, DOCKER_MAX_PORTS);
        c->ports = arena_alloc_n(arena, DockerPort, n);
        for (u32 i = 0; i < ports->item_count && c->port_count < n; i++) {
            const JsonValue *p = ports->items[i];
            i64 priv = json_int(json_get(p, "PrivatePort"), -1);
            i64 pub = json_int(json_get(p, "PublicPort"), 0);
            if (priv < 0 || priv > 65535) continue;
            if (pub < 0 || pub > 65535) pub = 0;
            c->ports[c->port_count++] = (DockerPort){
                .private_port = (u16)priv,
                .public_port = (u16)pub,
                .ip = text_of(arena, json_get(p, "IP"), DOCKER_MAX_TEXT),
                .type = text_of(arena, json_get(p, "Type"), DOCKER_MAX_TEXT),
            };
        }
    }
    decode_networks(arena, json_path(v, "NetworkSettings.Networks"), &c->networks,
                    &c->network_count);
    const JsonValue *mounts = json_get(v, "Mounts");
    if (mounts && mounts->type == JSON_ARRAY && mounts->item_count) {
        u32 n = MIN(mounts->item_count, DOCKER_MAX_MOUNTS);
        c->mounts = arena_alloc_n(arena, DockerMount, n);
        for (u32 i = 0; i < mounts->item_count && c->mount_count < n; i++) {
            const JsonValue *m = mounts->items[i];
            if (m->type != JSON_OBJECT) continue;
            c->mounts[c->mount_count++] = (DockerMount){
                .type = text_of(arena, json_get(m, "Type"), DOCKER_MAX_TEXT),
                .source = text_of(arena, json_get(m, "Source"), DOCKER_MAX_VALUE),
                .destination = text_of(arena, json_get(m, "Destination"), DOCKER_MAX_VALUE),
                .read_only = !json_bool(json_get(m, "RW"), true),
            };
        }
    }
    return true;
}

bool docker_decode_list(Arena *arena, Str json, DockerContainer **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    Str perr = {0};
    JsonValue *root = json_parse(scratch.arena, json, &perr);
    bool ok = false;
    if (!root) {
        set_error(arena, error, "the list is not JSON: %.*s", (int)MIN(perr.len, 160), perr.ptr);
    } else if (root->type != JSON_ARRAY) {
        set_error(arena, error, "the list is not an array");
    } else {
        // A longer list keeps its first containers rather than failing.
        u32 n = MIN(root->item_count, DOCKER_MAX_CONTAINERS);
        DockerContainer *list = n ? arena_alloc_n(arena, DockerContainer, n) : NULL;
        ok = true;
        for (u32 i = 0; i < n && ok; i++)
            ok = decode_container(arena, root->items[i], &list[i], error, i);
        if (ok) {
            *out = list;
            *count = n;
        }
    }
    scratch_end(scratch);
    return ok;
}

static bool decode_pod(Arena *arena, const JsonValue *v, DockerPod *out, Str *error, u32 index) {
    memset(out, 0, sizeof *out);
    if (!v || v->type != JSON_OBJECT) {
        set_error(arena, error, "pod %u is not an object", index);
        return false;
    }
    out->id = text_of(arena, json_get(v, "Id"), DOCKER_MAX_TEXT);
    out->name = text_of(arena, json_get(v, "Name"), DOCKER_POD_NAME - 1);
    out->infra_id = text_of(arena, json_get(v, "InfraId"), DOCKER_MAX_TEXT);
    const JsonValue *list = json_get(v, "Containers");
    if (!list || list->type != JSON_ARRAY) return true;
    u32 n = MIN(list->item_count, DOCKER_MAX_CONTAINERS);
    out->containers = n ? arena_alloc_n(arena, Str, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        Str id = text_of(arena, json_get(list->items[i], "Id"), DOCKER_MAX_TEXT);
        if (id.len) out->containers[out->container_count++] = id;
    }
    return true;
}

bool docker_decode_pods(Arena *arena, Str json, DockerPod **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    Str perr = {0};
    JsonValue *root = json_parse(scratch.arena, json, &perr);
    bool ok = false;
    if (!root) {
        set_error(arena, error, "the pods are not JSON: %.*s", (int)MIN(perr.len, 160), perr.ptr);
    } else if (root->type != JSON_ARRAY) {
        set_error(arena, error, "the pods are not an array");
    } else {
        u32 n = MIN(root->item_count, DOCKER_MAX_PODS);
        DockerPod *pods = n ? arena_alloc_n(arena, DockerPod, n) : NULL;
        ok = true;
        for (u32 i = 0; i < n && ok; i++)
            ok = decode_pod(arena, root->items[i], &pods[i], error, i);
        if (ok) {
            *out = pods;
            *count = n;
        }
    }
    scratch_end(scratch);
    return ok;
}

// Joins the strings of an array by spaces, cut at max.
static Str join_strings(Arena *arena, Str first, const JsonValue *list, u32 skip, usize max) {
    ArenaMark scratch = scratch_begin(arena);
    ByteBuf b = {0};
    if (first.len) array_append(&b, (const u8 *)first.ptr, first.len);
    if (list && list->type == JSON_ARRAY) {
        for (u32 i = skip; i < list->item_count && b.len <= max; i++) {
            if (list->items[i]->type != JSON_STRING) continue;
            if (b.len) array_push(&b, ' ');
            Str s = list->items[i]->string;
            array_append(&b, (const u8 *)s.ptr, MIN(s.len, max + 1));
        }
    }
    Str r = docker_clean(arena, (Str){(const char *)b.items, b.len}, max);
    array_free(&b);
    scratch_end(scratch);
    return r;
}

bool docker_decode_inspect(Arena *arena, Str json, DockerInspect *out, Str *error) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    Str perr = {0};
    JsonValue *v = json_parse(scratch.arena, json, &perr);
    bool ok = false;
    const JsonValue *id = json_get(v, "Id");
    if (!v) {
        set_error(arena, error, "the inspect reply is not JSON: %.*s", (int)MIN(perr.len, 160),
                  perr.ptr);
    } else if (v->type != JSON_OBJECT) {
        set_error(arena, error, "the inspect reply is not an object");
    } else if (!id || id->type != JSON_STRING || id->string.len == 0) {
        set_error(arena, error, "the inspect reply has no Id");
    } else {
        ok = true;
        out->id = docker_clean(arena, id->string, DOCKER_MAX_TEXT);
        const JsonValue *env = json_path(v, "Config.Env");
        if (env && env->type == JSON_ARRAY && env->item_count) {
            u32 n = MIN(env->item_count, DOCKER_MAX_ENV);
            out->env = arena_alloc_n(arena, DockerEnv, n);
            for (u32 i = 0; i < env->item_count && out->env_count < n; i++) {
                if (env->items[i]->type != JSON_STRING) continue;
                Str s = env->items[i]->string;
                usize eq = str_find_char(s, '=');
                Str name = eq == STR_NPOS ? s : str_sub(s, 0, eq);
                Str value = eq == STR_NPOS ? (Str){"", 0} : str_sub(s, eq + 1, s.len);
                if (name.len == 0) continue;
                out->env[out->env_count++] =
                    (DockerEnv){docker_clean(arena, name, DOCKER_MAX_TEXT),
                                docker_clean(arena, value, DOCKER_MAX_VALUE)};
            }
        }
        decode_networks(arena, json_path(v, "NetworkSettings.Networks"), &out->networks,
                        &out->network_count);
        Str health = json_str(json_path(v, "State.Health.Status"), S(""));
        out->health = str_eq(health, S("healthy"))     ? DOCKER_HEALTH_HEALTHY
                      : str_eq(health, S("unhealthy")) ? DOCKER_HEALTH_UNHEALTHY
                      : str_eq(health, S("starting"))  ? DOCKER_HEALTH_STARTING
                                                       : DOCKER_HEALTH_NONE;
        const JsonValue *log = json_path(v, "State.Health.Log");
        if (log && log->type == JSON_ARRAY && log->item_count)
            out->health_log = text_of(arena, json_get(log->items[log->item_count - 1], "Output"),
                                      DOCKER_MAX_TEXT);
        const JsonValue *test = json_path(v, "Config.Healthcheck.Test");
        Str kind = json_str(json_at(test, 0), S(""));
        if (!str_eq(kind, S("NONE"))) {
            // ["CMD-SHELL", "pg_isready"]: the first word says how, the rest is the command.
            u32 skip = str_eq(kind, S("CMD")) || str_eq(kind, S("CMD-SHELL")) ? 1 : 0;
            out->health_test = join_strings(arena, (Str){0}, test, skip, DOCKER_MAX_VALUE);
        }
        out->memory_limit = num_u64(json_path(v, "HostConfig.Memory"));
        out->nano_cpus = num_u64(json_path(v, "HostConfig.NanoCpus"));
        out->restart_policy =
            text_of(arena, json_path(v, "HostConfig.RestartPolicy.Name"), DOCKER_MAX_TEXT);
        out->command = join_strings(arena, json_str(json_get(v, "Path"), S("")),
                                    json_get(v, "Args"), 0, DOCKER_MAX_VALUE);
        out->created = text_of(arena, json_get(v, "Created"), DOCKER_MAX_TEXT);
        out->started_at = text_of(arena, json_path(v, "State.StartedAt"), DOCKER_MAX_TEXT);
        i64 code = json_int(json_path(v, "State.ExitCode"), 0);
        out->exit_code = (i32)CLAMP(code, INT32_MIN, INT32_MAX);
        out->tty = json_bool(json_path(v, "Config.Tty"), false);
    }
    scratch_end(scratch);
    return ok;
}

bool docker_decode_stats(Arena *scratch, Str json, DockerStats *out, Str *error) {
    memset(out, 0, sizeof *out);
    ArenaMark mark = arena_mark(scratch);
    Str perr = {0};
    JsonValue *v = json_parse(scratch, json, &perr);
    if (!v || v->type != JSON_OBJECT) {
        arena_reset_to(mark);
        set_error(scratch, error,
                  v ? "the stats reply is not an object" : "the stats reply is not JSON");
        return false;
    }
    const JsonValue *total = json_path(v, "cpu_stats.cpu_usage.total_usage");
    const JsonValue *usage = json_path(v, "memory_stats.usage");
    out->cpu_total = num_u64(total);
    out->system = num_u64(json_path(v, "cpu_stats.system_cpu_usage"));
    u64 online = num_u64(json_path(v, "cpu_stats.online_cpus"));
    if (online == 0) {
        const JsonValue *per = json_path(v, "cpu_stats.cpu_usage.percpu_usage");
        if (per && per->type == JSON_ARRAY) online = per->item_count;
    }
    out->online_cpus = (u32)CLAMP(online, 1, 4096);
    out->memory_usage = num_u64(usage);
    out->memory_limit = num_u64(json_path(v, "memory_stats.limit"));
    const JsonValue *inactive = json_path(v, "memory_stats.stats.inactive_file");
    if (!is_num(inactive)) inactive = json_path(v, "memory_stats.stats.total_inactive_file");
    out->memory_inactive = num_u64(inactive);
    out->valid = is_num(total) && is_num(usage);
    arena_reset_to(mark);
    return true;
}

f64 docker_cpu_percent(const DockerStats *prev, const DockerStats *cur) {
    if (!prev || !cur || !prev->valid || !cur->valid) return -1;
    if (cur->cpu_total < prev->cpu_total || cur->system <= prev->system) return -1;
    f64 cpu = (f64)(cur->cpu_total - prev->cpu_total);
    f64 sys = (f64)(cur->system - prev->system);
    u32 cpus = cur->online_cpus ? cur->online_cpus : 1;
    return cpu / sys * (f64)cpus * 100.0;
}

u64 docker_memory_bytes(const DockerStats *s) {
    return s->memory_usage > s->memory_inactive ? s->memory_usage - s->memory_inactive : 0;
}

// A JSON number holds 53 bits exactly and timeNano needs 61: its digits are read from the text.
// The first "timeNano" key followed by an integer counts; anything else gives `fallback`.
static i64 raw_int(Str json, Str key, i64 fallback) {
    for (usize at = 0; at < json.len;) {
        usize k = str_find(str_sub(json, at, json.len), key);
        if (k == STR_NPOS) break;
        usize i = at + k + key.len;
        at = i;
        while (i < json.len && (json.ptr[i] == ' ' || json.ptr[i] == '\t')) i++;
        if (i >= json.len || json.ptr[i] != ':') continue;
        i++;
        while (i < json.len && (json.ptr[i] == ' ' || json.ptr[i] == '\t')) i++;
        u64 v = 0;
        usize digits = 0;
        while (i < json.len && json.ptr[i] >= '0' && json.ptr[i] <= '9' && digits < 19) {
            v = v * 10 + (u64)(json.ptr[i] - '0');
            i++;
            digits++;
        }
        if (digits == 0 || (i < json.len && json.ptr[i] >= '0' && json.ptr[i] <= '9') ||
            v > (u64)INT64_MAX)
            return fallback;
        return (i64)v;
    }
    return fallback;
}

static DockerEventKind event_kind(Str action) {
    static const struct {
        const char *name;
        DockerEventKind kind;
    } k_kinds[] = {
        {"create", DOCKER_EV_CREATE},   {"start", DOCKER_EV_START},
        {"stop", DOCKER_EV_STOP},       {"die", DOCKER_EV_DIE},
        {"kill", DOCKER_EV_KILL},       {"restart", DOCKER_EV_RESTART},
        {"pause", DOCKER_EV_PAUSE},     {"unpause", DOCKER_EV_UNPAUSE},
        {"destroy", DOCKER_EV_DESTROY}, {"rename", DOCKER_EV_RENAME},
    };
    if (str_starts_with(action, S("health_status"))) return DOCKER_EV_HEALTH;
    for (usize i = 0; i < ARRAY_LEN(k_kinds); i++)
        if (str_eq(action, str_from_cstr(k_kinds[i].name))) return k_kinds[i].kind;
    return DOCKER_EV_OTHER;
}

bool docker_decode_event(Arena *arena, Str json, DockerEvent *out, Str *error) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    JsonValue *v = json_parse(scratch.arena, json, NULL);
    bool ok = false;
    if (!v || v->type != JSON_OBJECT) {
        set_error(arena, error, "the event is not a JSON object");
    } else {
        const JsonValue *action = json_get(v, "Action");
        if (!action || action->type != JSON_STRING) action = json_get(v, "status");
        const JsonValue *id = json_path(v, "Actor.ID");
        if (!id || id->type != JSON_STRING) id = json_get(v, "id");
        if (!action || action->type != JSON_STRING) {
            set_error(arena, error, "the event has no Action");
        } else if (!id || id->type != JSON_STRING) {
            set_error(arena, error, "the event has no id");
        } else {
            ok = true;
            out->action = docker_clean(arena, action->string, DOCKER_MAX_TEXT);
            out->kind = event_kind(out->action);
            Str type = json_str(json_get(v, "Type"), S("container"));
            if (!str_eq(type, S("container"))) out->kind = DOCKER_EV_OTHER;
            out->id = docker_clean(arena, id->string, DOCKER_MAX_TEXT);
            out->name = text_of(arena, json_path(v, "Actor.Attributes.name"), DOCKER_MAX_TEXT);
            out->time = json_int(json_get(v, "time"), 0);
            const JsonValue *nano = json_get(v, "timeNano");
            out->time_nano = nano && nano->type == JSON_NUMBER
                                 ? raw_int(json, S("\"timeNano\""), json_int(nano, 0))
                                 : 0;
        }
    }
    scratch_end(scratch);
    return ok;
}

// "1.47" into its two numbers. False unless it is digits, a dot, digits.
static bool parse_api(Str s, u32 *major, u32 *minor) {
    usize dot = str_find_char(s, '.');
    if (dot == STR_NPOS || dot == 0 || dot + 1 >= s.len) return false;
    u64 a = 0, b = 0;
    for (usize i = 0; i < s.len; i++) {
        if (i == dot) continue;
        char c = s.ptr[i];
        if (c < '0' || c > '9') return false;
        u64 *t = i < dot ? &a : &b;
        *t = *t * 10 + (u64)(c - '0');
        if (*t > 100000) return false;
    }
    *major = (u32)a;
    *minor = (u32)b;
    return true;
}

bool docker_decode_version(Arena *arena, Str json, DockerVersion *out, Str *error) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    JsonValue *v = json_parse(scratch.arena, json, NULL);
    bool ok = false;
    if (!v || v->type != JSON_OBJECT) {
        set_error(arena, error, "the version reply is not a JSON object");
    } else {
        Str api = json_str(json_get(v, "ApiVersion"), S(""));
        if (!parse_api(api, &out->api_major, &out->api_minor)) {
            set_error(arena, error, "the version reply has no ApiVersion");
        } else {
            ok = true;
            out->api_version = docker_clean(arena, api, DOCKER_MAX_TEXT);
            out->version = text_of(arena, json_get(v, "Version"), DOCKER_MAX_TEXT);
            out->os = text_of(arena, json_get(v, "Os"), DOCKER_MAX_TEXT);
            out->arch = text_of(arena, json_get(v, "Arch"), DOCKER_MAX_TEXT);
        }
    }
    scratch_end(scratch);
    return ok;
}

Str docker_error_message(Arena *arena, Str body) {
    ArenaMark scratch = scratch_begin(arena);
    JsonValue *v = json_parse(scratch.arena, body, NULL);
    const JsonValue *m = json_get(v, "message");
    Str r = m && m->type == JSON_STRING ? docker_clean(arena, m->string, DOCKER_MAX_TEXT)
                                        : docker_clean(arena, str_trim(body), DOCKER_MAX_TEXT);
    scratch_end(scratch);
    return r;
}

bool docker_api_supported(const DockerVersion *v) {
    return v->api_major > DOCKER_API_MAJOR ||
           (v->api_major == DOCKER_API_MAJOR && v->api_minor >= DOCKER_API_MINOR);
}

// --- the machine ------------------------------------------------------------------------------

static void copy_network(Arena *a, DockerNetwork *d, const DockerNetwork *s) {
    d->name = str_dup(a, s->name);
    d->address = str_dup(a, s->address);
    d->alias_count = MIN(s->alias_count, DOCKER_MAX_ALIASES);
    for (u32 i = 0; i < d->alias_count; i++) d->aliases[i] = str_dup(a, s->aliases[i]);
}

static void copy_container(Arena *a, DockerContainer *d, const DockerContainer *s) {
    *d = *s;
    d->id = str_dup(a, s->id);
    d->name = str_dup(a, s->name);
    d->image = str_dup(a, s->image);
    d->image_id = str_dup(a, s->image_id);
    d->command = str_dup(a, s->command);
    d->status = str_dup(a, s->status);
    d->labels = s->label_count ? arena_alloc_n(a, DockerLabel, s->label_count) : NULL;
    for (u32 i = 0; i < s->label_count; i++)
        d->labels[i] = (DockerLabel){str_dup(a, s->labels[i].key), str_dup(a, s->labels[i].value)};
    d->ports = s->port_count ? arena_alloc_n(a, DockerPort, s->port_count) : NULL;
    for (u32 i = 0; i < s->port_count; i++) {
        d->ports[i] = s->ports[i];
        d->ports[i].ip = str_dup(a, s->ports[i].ip);
        d->ports[i].type = str_dup(a, s->ports[i].type);
    }
    d->networks = s->network_count ? arena_alloc_n(a, DockerNetwork, s->network_count) : NULL;
    for (u32 i = 0; i < s->network_count; i++) copy_network(a, &d->networks[i], &s->networks[i]);
    d->mounts = s->mount_count ? arena_alloc_n(a, DockerMount, s->mount_count) : NULL;
    for (u32 i = 0; i < s->mount_count; i++) {
        d->mounts[i] = s->mounts[i];
        d->mounts[i].type = str_dup(a, s->mounts[i].type);
        d->mounts[i].source = str_dup(a, s->mounts[i].source);
        d->mounts[i].destination = str_dup(a, s->mounts[i].destination);
    }
}

static bool network_equal(const DockerNetwork *a, const DockerNetwork *b) {
    if (!str_eq(a->name, b->name) || !str_eq(a->address, b->address) ||
        a->alias_count != b->alias_count)
        return false;
    for (u32 i = 0; i < a->alias_count; i++)
        if (!str_eq(a->aliases[i], b->aliases[i])) return false;
    return true;
}

static bool container_equal(const DockerContainer *a, const DockerContainer *b) {
    if (!str_eq(a->id, b->id) || !str_eq(a->name, b->name) || !str_eq(a->image, b->image) ||
        !str_eq(a->image_id, b->image_id) || !str_eq(a->command, b->command) ||
        a->created != b->created || a->state != b->state || !str_eq(a->status, b->status) ||
        a->label_count != b->label_count || a->port_count != b->port_count ||
        a->network_count != b->network_count || a->mount_count != b->mount_count)
        return false;
    for (u32 i = 0; i < a->label_count; i++)
        if (!str_eq(a->labels[i].key, b->labels[i].key) ||
            !str_eq(a->labels[i].value, b->labels[i].value))
            return false;
    for (u32 i = 0; i < a->port_count; i++) {
        const DockerPort *p = &a->ports[i], *q = &b->ports[i];
        if (p->private_port != q->private_port || p->public_port != q->public_port ||
            !str_eq(p->ip, q->ip) || !str_eq(p->type, q->type))
            return false;
    }
    for (u32 i = 0; i < a->network_count; i++)
        if (!network_equal(&a->networks[i], &b->networks[i])) return false;
    for (u32 i = 0; i < a->mount_count; i++) {
        const DockerMount *p = &a->mounts[i], *q = &b->mounts[i];
        if (!str_eq(p->type, q->type) || !str_eq(p->source, q->source) ||
            !str_eq(p->destination, q->destination) || p->read_only != q->read_only)
            return false;
    }
    return true;
}

static void copy_inspect(Arena *a, DockerInspect *d, const DockerInspect *s) {
    *d = *s;
    d->id = str_dup(a, s->id);
    d->env = s->env_count ? arena_alloc_n(a, DockerEnv, s->env_count) : NULL;
    for (u32 i = 0; i < s->env_count; i++)
        d->env[i] = (DockerEnv){str_dup(a, s->env[i].name), str_dup(a, s->env[i].value)};
    d->networks = s->network_count ? arena_alloc_n(a, DockerNetwork, s->network_count) : NULL;
    for (u32 i = 0; i < s->network_count; i++) copy_network(a, &d->networks[i], &s->networks[i]);
    d->health_log = str_dup(a, s->health_log);
    d->health_test = str_dup(a, s->health_test);
    d->restart_policy = str_dup(a, s->restart_policy);
    d->command = str_dup(a, s->command);
    d->created = str_dup(a, s->created);
    d->started_at = str_dup(a, s->started_at);
}

static bool inspect_equal(const DockerInspect *a, const DockerInspect *b) {
    if (!str_eq(a->id, b->id) || a->env_count != b->env_count ||
        a->network_count != b->network_count || a->health != b->health ||
        !str_eq(a->health_log, b->health_log) || !str_eq(a->health_test, b->health_test) ||
        a->memory_limit != b->memory_limit || a->nano_cpus != b->nano_cpus ||
        !str_eq(a->restart_policy, b->restart_policy) || !str_eq(a->command, b->command) ||
        !str_eq(a->created, b->created) || !str_eq(a->started_at, b->started_at) ||
        a->exit_code != b->exit_code || a->tty != b->tty)
        return false;
    for (u32 i = 0; i < a->env_count; i++)
        if (!str_eq(a->env[i].name, b->env[i].name) || !str_eq(a->env[i].value, b->env[i].value))
            return false;
    for (u32 i = 0; i < a->network_count; i++)
        if (!network_equal(&a->networks[i], &b->networks[i])) return false;
    return true;
}

static void entry_free(DockerEntry *e) {
    if (!e) return;
    arena_free(e->arena);
    if (e->inspect_arena) arena_free(e->inspect_arena);
    free(e);
}

void docker_machine_free(DockerMachine *m) {
    for (usize i = 0; i < m->entries.len; i++) entry_free(m->entries.items[i]);
    array_free(&m->entries);
    array_free(&m->pods);
    m->generation = m->stats_generation = 0;
}

static int by_name(const void *a, const void *b) {
    const DockerEntry *x = *(DockerEntry *const *)a, *y = *(DockerEntry *const *)b;
    int c = str_cmp(x->c.name, y->c.name);
    return c ? c : str_cmp(x->c.id, y->c.id);
}

static int by_id(const void *a, const void *b) {
    const DockerEntry *x = *(DockerEntry *const *)a, *y = *(DockerEntry *const *)b;
    return str_cmp(x->c.id, y->c.id);
}

// Binary search in entries sorted by id.
static i64 find_sorted(DockerEntry **sorted, usize n, Str id) {
    usize lo = 0, hi = n;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2;
        int c = str_cmp(sorted[mid]->c.id, id);
        if (c == 0) return (i64)mid;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return -1;
}

static DockerEntry *entry_new(const DockerContainer *c, u64 now_ns) {
    DockerEntry *e = calloc(1, sizeof *e);
    ASSERT(e);
    e->arena = arena_new(KB(4));
    copy_container(e->arena, &e->c, c);
    e->inspect_wanted = true;
    e->cpu = -1;
    e->stats_due_ns = now_ns;
    if (c->state == DOCKER_RESTARTING) e->restarting_since_ns = now_ns;
    return e;
}

static int member_by_id(const void *a, const void *b) {
    return strcmp(((const DockerPodMember *)a)->id, ((const DockerPodMember *)b)->id);
}

// The entry's pod from the machine's pods. True when it changed.
static bool apply_pod(const DockerMachine *m, DockerEntry *e) {
    DockerPodMember key = {0};
    snprintf(key.id, sizeof key.id, "%.*s", STR_ARG(e->c.id));
    const DockerPodMember *found =
        m->pods.len && e->c.id.len < sizeof key.id
            ? bsearch(&key, m->pods.items, m->pods.len, sizeof key, member_by_id)
            : NULL;
    const char *pod = found ? found->pod : "";
    bool infra = found && found->infra;
    if (!strcmp(e->pod, pod) && e->infra == infra) return false;
    snprintf(e->pod, sizeof e->pod, "%s", pod);
    e->infra = infra;
    return true;
}

void docker_machine_set_pods(DockerMachine *m, const DockerPod *pods, u32 count) {
    array_clear(&m->pods);
    for (u32 p = 0; p < count; p++) {
        for (u32 k = 0; k < pods[p].container_count; k++) {
            Str id = pods[p].containers[k];
            DockerPodMember member = {.infra = str_eq(id, pods[p].infra_id)};
            if (id.len >= sizeof member.id) continue;
            snprintf(member.id, sizeof member.id, "%.*s", STR_ARG(id));
            snprintf(member.pod, sizeof member.pod, "%.*s", STR_ARG(pods[p].name));
            array_push(&m->pods, member);
        }
    }
    if (m->pods.len) qsort(m->pods.items, m->pods.len, sizeof *m->pods.items, member_by_id);
    bool changed = false;
    for (usize i = 0; i < m->entries.len; i++) changed |= apply_pod(m, m->entries.items[i]);
    if (changed) m->generation++;
}

void docker_machine_merge(DockerMachine *m, const DockerContainer *list, u32 count, u64 now_ns) {
    usize old_n = m->entries.len;
    DockerEntry **sorted = old_n ? malloc(old_n * sizeof *sorted) : NULL;
    if (old_n) {
        ASSERT(sorted);
        memcpy(sorted, m->entries.items, old_n * sizeof *sorted);
        qsort(sorted, old_n, sizeof *sorted, by_id);
    }
    for (usize i = 0; i < old_n; i++) sorted[i]->seen = false;
    Array(DockerEntry *) next = {0};
    bool changed = false;
    for (u32 i = 0; i < count; i++) {
        const DockerContainer *c = &list[i];
        i64 at = find_sorted(sorted, old_n, c->id);
        DockerEntry *e = at >= 0 ? sorted[at] : NULL;
        if (e && e->seen) continue; // the same id twice in one list: the first wins
        if (!e) {
            e = entry_new(c, now_ns);
            apply_pod(m, e);
            changed = true;
        } else if (!container_equal(&e->c, c)) {
            DockerState was = e->c.state;
            arena_clear(e->arena);
            copy_container(e->arena, &e->c, c);
            if (c->state == DOCKER_RESTARTING && was != DOCKER_RESTARTING &&
                !e->restarting_since_ns)
                e->restarting_since_ns = now_ns;
            if (c->state != DOCKER_RESTARTING) e->restarting_since_ns = 0;
            if (was != DOCKER_RUNNING && c->state == DOCKER_RUNNING) e->stats_due_ns = now_ns;
            changed = true;
        }
        e->seen = true;
        array_push(&next, e);
    }
    for (usize i = 0; i < old_n; i++) {
        if (!sorted[i]->seen) {
            entry_free(sorted[i]);
            changed = true;
        }
    }
    free(sorted);
    if (next.len) qsort(next.items, next.len, sizeof *next.items, by_name);
    array_free(&m->entries);
    m->entries.items = next.items;
    m->entries.len = next.len;
    m->entries.cap = next.cap;
    if (changed) m->generation++;
}

DockerEntry *docker_machine_find(DockerMachine *m, Str id) {
    if (id.len == 0) return NULL;
    for (usize i = 0; i < m->entries.len; i++)
        if (str_eq(m->entries.items[i]->c.id, id)) return m->entries.items[i];
    return NULL;
}

void docker_machine_set_inspect(DockerMachine *m, const DockerInspect *inspect) {
    DockerEntry *e = docker_machine_find(m, inspect->id);
    if (!e) return;
    e->inspect_wanted = false;
    if (e->inspect && inspect_equal(e->inspect, inspect)) return;
    if (e->inspect_arena)
        arena_clear(e->inspect_arena);
    else
        e->inspect_arena = arena_new(KB(4));
    e->inspect = arena_alloc(e->inspect_arena, DockerInspect);
    copy_inspect(e->inspect_arena, e->inspect, inspect);
    m->generation++;
}

void docker_machine_add_stats(DockerMachine *m, Str id, const DockerStats *s, u64 now_ns) {
    DockerEntry *e = docker_machine_find(m, id);
    if (!e) return;
    m->stats_generation++;
    if (!s->valid) {
        // A stopped container's reply has no counters: nothing to show, and no previous sample.
        e->cpu = -1;
        e->has_prev = false;
        return;
    }
    e->cpu = e->has_prev ? docker_cpu_percent(&e->prev, s) : -1;
    e->memory = docker_memory_bytes(s);
    e->memory_limit = s->memory_limit;
    e->prev = *s;
    e->has_prev = true;
    // Samples older than the window go first, so the ring holds the last ten minutes.
    while (e->ring_count) {
        u32 oldest = (e->ring_head + DOCKER_STATS_RING - e->ring_count) % DOCKER_STATS_RING;
        if (now_ns >= e->sample_ns[oldest] &&
            now_ns - e->sample_ns[oldest] <= DOCKER_STATS_WINDOW_NS)
            break;
        e->ring_count--;
    }
    e->sample_ns[e->ring_head] = now_ns;
    e->cpu_ring[e->ring_head] = e->cpu < 0 ? 0.0f : (f32)e->cpu;
    e->memory_ring[e->ring_head] = (f32)((f64)e->memory / (1024.0 * 1024.0));
    e->ring_head = (e->ring_head + 1) % DOCKER_STATS_RING;
    if (e->ring_count < DOCKER_STATS_RING) e->ring_count++;
}

void docker_stats_columns(const DockerEntry *e, u64 now_ns, u64 slot_ns, u32 slots, f32 *cpu,
                          f32 *memory) {
    for (u32 i = 0; i < slots; i++) cpu[i] = memory[i] = -1;
    if (!slots || !slot_ns) return;
    // Both read only once have_prev is set.
    i64 prev_col = -1; // mutate: ignore (read only after a reading)
    u64 prev_ns = 0;   // mutate: ignore (read only after a reading)
    bool have_prev = false;
    for (u32 k = 0; k < e->ring_count; k++) {
        u32 at = (e->ring_head + DOCKER_STATS_RING - e->ring_count + k) % DOCKER_STATS_RING;
        u64 t = e->sample_ns[at];
        if (t > now_ns) break; // from a later clock reading than the chart's: not yet
        u64 age = (now_ns - t) / slot_ns;
        // At age == slots the column is -1 either way.
        i64 col = age < slots ? (i64)slots - 1 - (i64)age : -1; // mutate: ignore (see above)
        if (col >= 0) {
            // t == prev_ns is the same column: `>` there changes nothing.
            bool close = have_prev && t >= prev_ns && t - prev_ns <= slot_ns + slot_ns / 2;
            for (i64 c = close ? MIN(prev_col + 1, col) : col; c <= col; c++) {
                cpu[c] = e->cpu_ring[at];
                memory[c] = e->memory_ring[at];
            }
        }
        prev_col = col;
        prev_ns = t;
        have_prev = true;
    }
}

static void note_event(DockerEntry *e, const DockerEvent *ev) {
    if (e->event_count == DOCKER_EVENT_LOG) {
        memmove(e->events, e->events + 1, (DOCKER_EVENT_LOG - 1) * sizeof e->events[0]);
        e->event_count--;
    }
    DockerEventNote *n = &e->events[e->event_count++];
    n->time = ev->time;
    usize len = MIN(ev->action.len, sizeof n->action - 1);
    while (len > 0 && len < ev->action.len && ((u8)ev->action.ptr[len] & 0xC0) == 0x80) len--;
    memcpy(n->action, ev->action.ptr, len);
    n->action[len] = 0;
}

bool docker_machine_event(DockerMachine *m, const DockerEvent *ev, u64 now_ns) {
    if (ev->kind == DOCKER_EV_OTHER) return false;
    DockerEntry *e = docker_machine_find(m, ev->id);
    if (!e && ev->name.len) {
        for (usize i = 0; i < m->entries.len && !e; i++)
            if (str_eq(m->entries.items[i]->c.name, ev->name)) e = m->entries.items[i];
    }
    bool list = false;
    switch (ev->kind) {
    case DOCKER_EV_CREATE:
    case DOCKER_EV_START:
    case DOCKER_EV_STOP:
    case DOCKER_EV_DIE:
    case DOCKER_EV_RESTART:
    case DOCKER_EV_PAUSE:
    case DOCKER_EV_UNPAUSE:
    case DOCKER_EV_DESTROY:
    case DOCKER_EV_RENAME:
        list = true;
        break;
    default:
        break;
    }
    if (!e) return list;
    note_event(e, ev);
    switch (ev->kind) {
    case DOCKER_EV_START:
        e->flash = DOCKER_FLASH_START;
        e->flash_ns = now_ns;
        e->stats_due_ns = now_ns;
        // Shown at once; the list that follows says the rest.
        if (e->c.state != DOCKER_RUNNING) {
            e->c.state = DOCKER_RUNNING;
            e->restarting_since_ns = 0;
            m->generation++;
        }
        break;
    case DOCKER_EV_STOP:
    case DOCKER_EV_DIE:
    case DOCKER_EV_KILL:
        e->flash = DOCKER_FLASH_STOP;
        e->flash_ns = now_ns;
        if (ev->kind == DOCKER_EV_DIE && e->c.state == DOCKER_RUNNING) {
            e->c.state = DOCKER_EXITED;
            e->cpu = -1;
            e->has_prev = false;
            m->generation++;
        }
        break;
    case DOCKER_EV_RESTART:
        e->flash = DOCKER_FLASH_RESTART;
        e->flash_ns = now_ns;
        e->restarting_since_ns = now_ns;
        break;
    default:
        break;
    }
    if (list || ev->kind == DOCKER_EV_HEALTH) e->inspect_wanted = true;
    return list;
}

void docker_machine_counts(const DockerMachine *m, u32 *running, u32 *total) {
    u32 r = 0, n = 0;
    for (usize i = 0; i < m->entries.len; i++) {
        const DockerEntry *e = m->entries.items[i];
        if (e->infra) continue;
        n++;
        r += e->c.state == DOCKER_RUNNING;
    }
    if (running) *running = r;
    if (total) *total = n;
}

void docker_machine_totals(const DockerMachine *m, f64 *cpu, u64 *memory) {
    f64 c = 0;
    u64 mem = 0;
    for (usize i = 0; i < m->entries.len; i++) {
        const DockerEntry *e = m->entries.items[i];
        if (e->c.state != DOCKER_RUNNING) continue;
        if (e->cpu > 0) c += e->cpu;
        mem += e->memory;
    }
    if (cpu) *cpu = c;
    if (memory) *memory = mem;
}

// --- the generated scene ----------------------------------------------------------------------

typedef struct GenService {
    const char *service, *image, *depends_on;
    u16 port;     // published, 0 none
    bool app;     // gets the connection strings in its environment
    bool virtual; // VIRTUAL_HOST: behind the project's nginx-proxy
    u32 memory_mb;
    f32 cpu;
} GenService;

static const GenService k_gen_services[] = {
    {"proxy", "nginxproxy/nginx-proxy:1.6", NULL, 80, false, false, 24, 0.3f},
    {"web", "ghcr.io/acme/web:2.3", "api", 3000, true, true, 140, 1.2f},
    {"api", "ghcr.io/acme/api:1.9", "postgres,redis,rabbitmq", 8080, true, true, 210, 3.5f},
    {"worker", "ghcr.io/acme/worker:1.9", "rabbitmq,postgres", 0, true, false, 180, 6.0f},
    {"postgres", "postgres:16", NULL, 0, false, false, 96, 0.8f},
    {"redis", "redis:7", NULL, 0, false, false, 12, 0.2f},
    {"rabbitmq", "rabbitmq:3-management", NULL, 15672, false, false, 130, 1.1f},
    {"scheduler", "ghcr.io/acme/scheduler:1.9", "postgres", 0, true, false, 60, 0.4f},
    {"mongo", "mongo:7", NULL, 0, false, false, 160, 0.9f},
    {"memcached", "memcached:1.6", NULL, 0, false, false, 20, 0.1f},
};

static Str gen_id(Arena *a, Str name) {
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, name.ptr, name.len);
    sha256_finish(&h, hex);
    return str_dup(a, str_from_cstr(hex));
}

void docker_machine_generate(DockerMachine *m, u32 projects, u32 per_project, u64 now_ns) {
    projects = MIN(projects, 256);
    per_project = MIN(per_project, 256);
    u32 total = projects * per_project;
    if (total == 0) {
        docker_machine_merge(m, NULL, 0, now_ns);
        return;
    }
    Arena *a = arena_new(MB(1));
    DockerContainer *list = arena_alloc_n(a, DockerContainer, total);
    DockerInspect *inspects = arena_alloc_n(a, DockerInspect, total);
    u32 nsvc = (u32)ARRAY_LEN(k_gen_services);
    for (u32 p = 0; p < projects; p++) {
        Str project = str_fmt(a, "project%02u", p + 1);
        Str net = str_fmt(a, "%.*s_default", STR_ARG(project));
        for (u32 k = 0; k < per_project; k++) {
            u32 i = p * per_project + k;
            const GenService *g = &k_gen_services[k % nsvc];
            u32 copy = k / nsvc;
            Str service =
                copy ? str_fmt(a, "%s-%u", g->service, copy + 1) : str_from_cstr(g->service);
            DockerContainer *c = &list[i];
            c->name = str_fmt(a, "%.*s-%.*s-1", STR_ARG(project), STR_ARG(service));
            c->id = gen_id(a, c->name);
            c->image = str_from_cstr(g->image);
            c->image_id = str_fmt(a, "sha256:%.*s", 64, gen_id(a, c->image).ptr);
            c->command = S("/entrypoint.sh");
            c->created = 1733700000 - (i64)i * 60;
            c->state = i % 17 == 16 ? DOCKER_EXITED : DOCKER_RUNNING;
            c->status = c->state == DOCKER_RUNNING ? S("Up 3 hours") : S("Exited (0) 2 hours ago");
            c->labels = arena_alloc_n(a, DockerLabel, 6);
            c->labels[c->label_count++] = (DockerLabel){S("com.docker.compose.project"), project};
            c->labels[c->label_count++] = (DockerLabel){S("com.docker.compose.service"), service};
            c->labels[c->label_count++] = (DockerLabel){S("com.docker.compose.project.working_dir"),
                                                        str_fmt(a, "/srv/%.*s", STR_ARG(project))};
            c->labels[c->label_count++] =
                (DockerLabel){S("com.docker.compose.project.config_files"),
                              str_fmt(a, "/srv/%.*s/docker-compose.prod.yml", STR_ARG(project))};
            c->labels[c->label_count++] = (DockerLabel){S("com.docker.compose.oneoff"), S("False")};
            if (g->depends_on) {
                // "a,b" into Compose's "a:service_started:false,b:service_started:false".
                Str deps = str_from_cstr(g->depends_on), out = {0};
                while (deps.len) {
                    usize comma = str_find_char(deps, ',');
                    Str one = comma == STR_NPOS ? deps : str_sub(deps, 0, comma);
                    out = str_fmt(a, "%.*s%s%.*s:service_started:false", STR_ARG(out),
                                  out.len ? "," : "", STR_ARG(one));
                    deps = comma == STR_NPOS ? (Str){0} : str_sub(deps, comma + 1, deps.len);
                }
                c->labels[c->label_count++] =
                    (DockerLabel){S("com.docker.compose.depends_on"), out};
            }
            if (g->port) {
                c->ports = arena_alloc(a, DockerPort);
                c->ports[0] = (DockerPort){.private_port = g->port,
                                           .public_port = (u16)(g->port + 10 * (p % 100)),
                                           .ip = S("0.0.0.0"),
                                           .type = S("tcp")};
                c->port_count = 1;
            }
            c->networks = arena_alloc(a, DockerNetwork);
            c->network_count = 1;
            c->networks[0].name = net;
            c->networks[0].address = str_fmt(a, "172.%u.0.%u", 18 + p % 200, 2 + k % 250);
            c->networks[0].aliases[0] = service;
            c->networks[0].alias_count = 1;

            DockerInspect *in = &inspects[i];
            in->id = c->id;
            in->networks = c->networks;
            in->network_count = 1;
            in->restart_policy = S("unless-stopped");
            in->command = c->command;
            in->created = S("2024-12-08T23:20:00.000000000Z");
            in->started_at = S("2024-12-09T06:00:00.000000000Z");
            in->env = arena_alloc_n(a, DockerEnv, 5);
            in->env[in->env_count++] = (DockerEnv){S("TZ"), S("UTC")};
            if (g->app) {
                in->env[in->env_count++] = (DockerEnv){
                    S("DATABASE_URL"), S("postgres://app:placeholder@postgres:5432/app")};
                in->env[in->env_count++] = (DockerEnv){S("REDIS_URL"), S("redis://redis:6379/0")};
                in->env[in->env_count++] =
                    (DockerEnv){S("AMQP_URL"), S("amqp://guest:placeholder@rabbitmq:5672/")};
            }
            if (g->virtual)
                in->env[in->env_count++] =
                    (DockerEnv){S("VIRTUAL_HOST"), str_fmt(a, "%.*s.%.*s.localhost",
                                                           STR_ARG(service), STR_ARG(project))};
        }
    }
    docker_machine_merge(m, list, total, now_ns);
    for (u32 i = 0; i < total; i++) docker_machine_set_inspect(m, &inspects[i]);
    // Two samples a second apart, so that every running card has CPU and memory.
    for (u32 i = 0; i < total; i++) {
        if (list[i].state != DOCKER_RUNNING) continue;
        const GenService *g = &k_gen_services[(i % per_project) % nsvc];
        u64 mem = (u64)g->memory_mb * 1024 * 1024 + (u64)(i % 7) * 3 * 1024 * 1024;
        DockerStats s0 = {.cpu_total = 1000000000ull * (i + 1),
                          .system = 4000000000000ull,
                          .online_cpus = 8,
                          .memory_usage = mem + 8 * 1024 * 1024,
                          .memory_inactive = 8 * 1024 * 1024,
                          .memory_limit = 8ull << 30,
                          .valid = true};
        DockerStats s1 = s0;
        s1.system += 8000000000ull; // one second on eight processors
        s1.cpu_total += (u64)((f64)g->cpu * (1.0 + (f64)(i % 5) * 0.1) * 1e7);
        docker_machine_add_stats(m, list[i].id, &s0,
                                 now_ns >= 1000000000ull ? now_ns - 1000000000ull : 0);
        docker_machine_add_stats(m, list[i].id, &s1, now_ns);
    }
    arena_free(a);
}
