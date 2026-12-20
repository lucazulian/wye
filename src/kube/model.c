#include "kube/model.h"

#include "base/json.h"
#include "base/utf8.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct KindInfo {
    const char *name, *path;
} KindInfo;

static const KindInfo k_kinds[KUBE_KIND_COUNT] = {
    [KUBE_NAMESPACE] = {"Namespace", "/api/v1/namespaces"},
    [KUBE_NODE] = {"Node", "/api/v1/nodes"},
    [KUBE_POD] = {"Pod", "/api/v1/pods"},
    [KUBE_DEPLOYMENT] = {"Deployment", "/apis/apps/v1/deployments"},
    [KUBE_STATEFULSET] = {"StatefulSet", "/apis/apps/v1/statefulsets"},
    [KUBE_DAEMONSET] = {"DaemonSet", "/apis/apps/v1/daemonsets"},
    [KUBE_REPLICASET] = {"ReplicaSet", "/apis/apps/v1/replicasets"},
    [KUBE_JOB] = {"Job", "/apis/batch/v1/jobs"},
    [KUBE_CRONJOB] = {"CronJob", "/apis/batch/v1/cronjobs"},
    [KUBE_SERVICE] = {"Service", "/api/v1/services"},
    [KUBE_INGRESS] = {"Ingress", "/apis/networking.k8s.io/v1/ingresses"},
    [KUBE_EVENT] = {"Event", "/api/v1/events"},
};

const char *kube_kind_name(KubeKind kind) {
    return (u32)kind < KUBE_KIND_COUNT ? k_kinds[kind].name : "?";
}

const char *kube_kind_path(KubeKind kind) {
    return (u32)kind < KUBE_KIND_COUNT ? k_kinds[kind].path : "";
}

bool kube_kind_parse(Str name, KubeKind *out) {
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        if (str_eq(name, str_from_cstr(k_kinds[k].name))) {
            *out = (KubeKind)k;
            return true;
        }
    }
    return false;
}

// --- decoding ---------------------------------------------------------------------------------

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

Str kube_clean(Arena *arena, Str text, usize max) {
    return utf8_clean_line(arena, text, max ? max : KUBE_MAX_TEXT);
}

static Str text(Arena *a, const JsonValue *v) {
    if (!v || v->type != JSON_STRING) return (Str){"", 0};
    return kube_clean(a, v->string, KUBE_MAX_TEXT);
}

static Str message_text(Arena *a, const JsonValue *v) {
    if (!v || v->type != JSON_STRING) return (Str){"", 0};
    return kube_clean(a, v->string, KUBE_MAX_MESSAGE);
}

// A count: a whole number that fits, else 0.
static i32 count_of(const JsonValue *v) {
    if (!v || v->type != JSON_NUMBER || !(v->number >= 0) || v->number > 1e9) return 0;
    return (i32)v->number;
}

i64 kube_parse_time(Str s) {
    char buf[40];
    if (s.len < 20 || s.len >= sizeof buf) return 0;
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = 0;
    int y, m, d, h, mi, se;
    char t, z;
    if (sscanf(buf, "%4d-%2d-%2d%c%2d:%2d:%2d%c", &y, &m, &d, &t, &h, &mi, &se, &z) != 8) return 0;
    if (t != 'T' || (z != 'Z' && z != '.')) return 0;
    if (m < 1 || m > 12 || d < 1 || d > 31 || y < 1970 || h > 23 || mi > 59 || se > 60) return 0;
    // Days from the civil date (Howard Hinnant's algorithm).
    i64 yy = y - (m <= 2);
    i64 era = yy / 400;
    i64 yoe = yy - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + se;
}

static void decode_labels(Arena *a, const JsonValue *obj, KubeLabel **out, u32 *count) {
    *out = NULL;
    *count = 0;
    if (!obj || obj->type != JSON_OBJECT || !obj->member_count) return;
    u32 n = MIN(obj->member_count, KUBE_MAX_LABELS);
    *out = arena_alloc_n(a, KubeLabel, n);
    for (u32 i = 0; i < n; i++) {
        (*out)[*count].key = kube_clean(a, obj->members[i].key, KUBE_MAX_TEXT);
        (*out)[*count].value = text(a, obj->members[i].value);
        (*count)++;
    }
}

// Items of an array, at most KUBE_MAX_LIST.
static u32 list_len(const JsonValue *v) {
    return v && v->type == JSON_ARRAY ? MIN(v->item_count, KUBE_MAX_LIST) : 0;
}

static void decode_owners(Arena *a, const JsonValue *list, KubeObject *o) {
    u32 n = list_len(list);
    o->owners = n ? arena_alloc_n(a, KubeOwner, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = list->items[i];
        o->owners[i] = (KubeOwner){.kind = text(a, json_get(v, "kind")),
                                   .name = text(a, json_get(v, "name")),
                                   .controller = json_bool(json_get(v, "controller"), false)};
    }
    o->owner_count = n;
}

static void decode_conditions(Arena *a, const JsonValue *list, KubeObject *o) {
    u32 n = list_len(list);
    o->conditions = n ? arena_alloc_n(a, KubeCondition, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = list->items[i];
        o->conditions[i] = (KubeCondition){.type = text(a, json_get(v, "type")),
                                           .status = text(a, json_get(v, "status")),
                                           .reason = text(a, json_get(v, "reason")),
                                           .message = message_text(a, json_get(v, "message"))};
    }
    o->condition_count = n;
}

// A pod spec's containers; with statuses, a pod's.
static void decode_containers(Arena *a, const JsonValue *spec, const JsonValue *statuses,
                              KubeObject *o) {
    const JsonValue *list = json_get(spec, "containers");
    u32 n = list_len(list);
    o->containers = n ? arena_alloc_n(a, KubeContainer, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = list->items[i];
        o->containers[i] = (KubeContainer){.name = text(a, json_get(v, "name")),
                                           .image = text(a, json_get(v, "image"))};
    }
    o->container_count = n;
    u32 s = list_len(statuses);
    for (u32 i = 0; i < s; i++) {
        const JsonValue *st = statuses->items[i];
        Str name = json_str(json_get(st, "name"), S(""));
        for (u32 k = 0; k < n; k++) {
            KubeContainer *c = &o->containers[k];
            if (!str_eq(str_sub(name, 0, KUBE_MAX_TEXT), c->name)) continue;
            c->ready = json_bool(json_get(st, "ready"), false);
            c->restarts = (u32)count_of(json_get(st, "restartCount"));
            const JsonValue *state = json_get(st, "state");
            static const char *const k_states[] = {"running", "waiting", "terminated"};
            for (u32 j = 0; j < ARRAY_LEN(k_states); j++) {
                const JsonValue *detail = json_get(state, k_states[j]);
                if (!detail || detail->type != JSON_OBJECT) continue;
                c->state = str_from_cstr(k_states[j]);
                c->reason = text(a, json_get(detail, "reason"));
            }
            break;
        }
    }
}

static void decode_ports(Arena *a, const JsonValue *list, KubeObject *o) {
    u32 n = list_len(list);
    o->ports = n ? arena_alloc_n(a, KubePort, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = list->items[i];
        const JsonValue *target = json_get(v, "targetPort");
        KubePort *p = &o->ports[i];
        *p = (KubePort){.name = text(a, json_get(v, "name")),
                        .protocol = text(a, json_get(v, "protocol")),
                        .port = count_of(json_get(v, "port")),
                        .target = count_of(target),
                        .node_port = count_of(json_get(v, "nodePort"))};
        if (target && target->type == JSON_STRING) p->name = text(a, target);
    }
    o->port_count = n;
}

static void decode_routes(Arena *a, const JsonValue *spec, KubeObject *o) {
    // The default backend first, then every path of every rule, up to KUBE_MAX_LIST.
    KubeRoute routes[KUBE_MAX_LIST];
    u32 n = 0;
    const JsonValue *def = json_path(spec, "defaultBackend.service");
    if (def) {
        routes[n++] = (KubeRoute){.service = text(a, json_get(def, "name")),
                                  .port = count_of(json_path(def, "port.number"))};
    }
    const JsonValue *rules = json_get(spec, "rules");
    for (u32 i = 0; i < list_len(rules); i++) {
        const JsonValue *rule = rules->items[i];
        Str host = text(a, json_get(rule, "host"));
        const JsonValue *paths = json_path(rule, "http.paths");
        for (u32 k = 0; k < list_len(paths) && n < KUBE_MAX_LIST; k++) {
            const JsonValue *svc = json_path(paths->items[k], "backend.service");
            if (!svc) continue;
            routes[n++] = (KubeRoute){.host = host,
                                      .path = text(a, json_get(paths->items[k], "path")),
                                      .service = text(a, json_get(svc, "name")),
                                      .port = count_of(json_path(svc, "port.number"))};
        }
    }
    o->routes = n ? arena_alloc_n(a, KubeRoute, n) : NULL;
    if (n) memcpy(o->routes, routes, n * sizeof routes[0]);
    o->route_count = n;
}

// A workload's selector, template labels and template containers.
static void decode_template(Arena *a, const JsonValue *spec, KubeObject *o) {
    decode_labels(a, json_path(spec, "selector.matchLabels"), &o->selector, &o->selector_count);
    decode_labels(a, json_path(spec, "template.metadata.labels"), &o->template_labels,
                  &o->template_label_count);
    decode_containers(a, json_path(spec, "template.spec"), NULL, o);
}

// The reason a pod is not well: the first container that waits or was ended with one, else the
// pod's own.
static Str pod_reason(Arena *a, const JsonValue *status, const KubeObject *o) {
    for (u32 i = 0; i < o->container_count; i++) {
        const KubeContainer *c = &o->containers[i];
        if (c->reason.len && !str_eq(c->state, S("running")) && !str_eq(c->reason, S("Completed")))
            return c->reason;
    }
    return text(a, json_get(status, "reason"));
}

static void decode_kind(Arena *a, const JsonValue *v, KubeObject *o) {
    const JsonValue *spec = json_get(v, "spec"), *status = json_get(v, "status");
    switch (o->kind) {
    case KUBE_POD:
        decode_containers(a, spec, json_get(status, "containerStatuses"), o);
        decode_conditions(a, json_get(status, "conditions"), o);
        o->phase = text(a, json_get(status, "phase"));
        o->node = text(a, json_get(spec, "nodeName"));
        o->pod_ip = text(a, json_get(status, "podIP"));
        o->reason = pod_reason(a, status, o);
        o->deleting = json_get(json_get(v, "metadata"), "deletionTimestamp") != NULL;
        break;
    case KUBE_DEPLOYMENT:
    case KUBE_STATEFULSET:
    case KUBE_REPLICASET: {
        decode_template(a, spec, o);
        decode_conditions(a, json_get(status, "conditions"), o);
        // An absent replicas is one, as the API defaults it.
        const JsonValue *replicas = json_get(spec, "replicas");
        o->desired = replicas ? count_of(replicas) : 1;
        o->ready = count_of(json_get(status, "readyReplicas"));
        o->updated = count_of(json_get(status, "updatedReplicas"));
        o->available = count_of(json_get(status, "availableReplicas"));
        break;
    }
    case KUBE_DAEMONSET:
        decode_template(a, spec, o);
        decode_conditions(a, json_get(status, "conditions"), o);
        o->desired = count_of(json_get(status, "desiredNumberScheduled"));
        o->ready = count_of(json_get(status, "numberReady"));
        o->updated = count_of(json_get(status, "updatedNumberScheduled"));
        o->available = count_of(json_get(status, "numberAvailable"));
        break;
    case KUBE_JOB: {
        decode_template(a, spec, o);
        decode_conditions(a, json_get(status, "conditions"), o);
        const JsonValue *completions = json_get(spec, "completions");
        o->desired = completions ? count_of(completions) : 1;
        o->ready = count_of(json_get(status, "ready"));
        o->available = count_of(json_get(status, "active"));
        o->succeeded = count_of(json_get(status, "succeeded"));
        o->failed = count_of(json_get(status, "failed"));
        break;
    }
    case KUBE_CRONJOB:
        decode_containers(a, json_path(spec, "jobTemplate.spec.template.spec"), NULL, o);
        o->schedule = text(a, json_get(spec, "schedule"));
        o->suspended = json_bool(json_get(spec, "suspend"), false);
        o->available = (i32)list_len(json_get(status, "active"));
        break;
    case KUBE_SERVICE:
        decode_labels(a, json_get(spec, "selector"), &o->selector, &o->selector_count);
        decode_ports(a, json_get(spec, "ports"), o);
        o->service_type = text(a, json_get(spec, "type"));
        o->cluster_ip = text(a, json_get(spec, "clusterIP"));
        break;
    case KUBE_INGRESS:
        decode_routes(a, spec, o);
        break;
    case KUBE_NODE: {
        decode_conditions(a, json_get(status, "conditions"), o);
        for (u32 i = 0; i < o->condition_count; i++)
            if (str_eq(o->conditions[i].type, S("Ready")))
                o->node_ready = str_eq(o->conditions[i].status, S("True"));
        o->kubelet = text(a, json_path(status, "nodeInfo.kubeletVersion"));
        break;
    }
    case KUBE_EVENT: {
        const JsonValue *about = json_get(v, "involvedObject");
        o->involved_kind = text(a, json_get(about, "kind"));
        o->involved_name = text(a, json_get(about, "name"));
        o->event_type = text(a, json_get(v, "type"));
        o->event_reason = text(a, json_get(v, "reason"));
        o->message = message_text(a, json_get(v, "message"));
        o->count = (u32)count_of(json_get(v, "count"));
        // The newest of the times an event may carry.
        static const char *const k_times[] = {"lastTimestamp", "eventTime", "firstTimestamp"};
        for (u32 i = 0; i < ARRAY_LEN(k_times) && !o->last_seen; i++)
            o->last_seen = kube_parse_time(json_str(json_get(v, k_times[i]), S("")));
        if (!o->last_seen) o->last_seen = o->created;
        break;
    }
    case KUBE_NAMESPACE:
        o->phase = text(a, json_get(status, "phase"));
        break;
    case KUBE_KIND_COUNT:
        break;
    }
}

bool kube_decode_object(Arena *arena, const JsonValue *v, KubeKind kind, KubeObject *out,
                        Str *error) {
    *out = (KubeObject){.kind = kind};
    if (!v || v->type != JSON_OBJECT || (u32)kind >= KUBE_KIND_COUNT) {
        set_error(arena, error, "an object was expected");
        return false;
    }
    const JsonValue *meta = json_get(v, "metadata");
    out->name = text(arena, json_get(meta, "name"));
    if (!out->name.len) {
        set_error(arena, error, "an object without a name");
        return false;
    }
    out->uid = text(arena, json_get(meta, "uid"));
    out->ns = text(arena, json_get(meta, "namespace"));
    out->resource_version = text(arena, json_get(meta, "resourceVersion"));
    out->created = kube_parse_time(json_str(json_get(meta, "creationTimestamp"), S("")));
    decode_labels(arena, json_get(meta, "labels"), &out->labels, &out->label_count);
    decode_owners(arena, json_get(meta, "ownerReferences"), out);
    decode_kind(arena, v, out);
    return true;
}

bool kube_decode_list(Arena *arena, Str json, KubeKind kind, KubeList *out, Str *error) {
    *out = (KubeList){0};
    Str why = {0};
    JsonValue *root = json_parse(arena, json, &why);
    if (!root || root->type != JSON_OBJECT) {
        set_error(arena, error, "the list is not JSON: %.*s", STR_ARG(why));
        return false;
    }
    const JsonValue *items = json_get(root, "items");
    if (items && items->type != JSON_ARRAY) {
        set_error(arena, error, "the list's items are not an array");
        return false;
    }
    u32 n = items ? MIN(items->item_count, KUBE_MAX_ITEMS) : 0;
    out->items = n ? arena_alloc_n(arena, KubeObject, n) : NULL;
    for (u32 i = 0; i < n; i++)
        if (kube_decode_object(arena, items->items[i], kind, &out->items[out->count], NULL))
            out->count++;
    out->resource_version = text(arena, json_path(root, "metadata.resourceVersion"));
    return true;
}

bool kube_decode_watch_event(Arena *arena, Str line, KubeKind kind, KubeWatchEvent *out,
                             Str *error) {
    *out = (KubeWatchEvent){0};
    Str why = {0};
    JsonValue *root = json_parse(arena, line, &why);
    if (!root || root->type != JSON_OBJECT) {
        set_error(arena, error, "the event is not JSON: %.*s", STR_ARG(why));
        return false;
    }
    Str type = json_str(json_get(root, "type"), S(""));
    const JsonValue *object = json_get(root, "object");
    static const char *const k_types[] = {"ADDED", "MODIFIED", "DELETED", "BOOKMARK", "ERROR"};
    i32 t = -1;
    for (u32 i = 0; i < ARRAY_LEN(k_types); i++)
        if (str_eq(type, str_from_cstr(k_types[i]))) t = (i32)i;
    if (t < 0) {
        set_error(arena, error, "an event of an unknown type");
        return false;
    }
    out->type = (KubeWatchType)t;
    if (out->type == KUBE_WATCH_ERROR) {
        out->code = count_of(json_get(object, "code"));
        out->message = message_text(arena, json_get(object, "message"));
        return true;
    }
    if (out->type == KUBE_WATCH_BOOKMARK) {
        out->object.kind = kind;
        out->object.resource_version = text(arena, json_path(object, "metadata.resourceVersion"));
        return true;
    }
    return kube_decode_object(arena, object, kind, &out->object, error);
}

bool kube_decode_config(Arena *arena, Str json, KubeConfig *out, Str *error) {
    *out = (KubeConfig){0};
    Str why = {0};
    JsonValue *root = json_parse(arena, json, &why);
    if (!root || root->type != JSON_OBJECT) {
        set_error(arena, error, "kubectl's configuration is not JSON: %.*s", STR_ARG(why));
        return false;
    }
    out->current = text(arena, json_get(root, "current-context"));
    const JsonValue *list = json_get(root, "contexts");
    u32 n = list && list->type == JSON_ARRAY ? MIN(list->item_count, KUBE_MAX_ITEMS) : 0;
    out->contexts = n ? arena_alloc_n(arena, KubeContext, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = list->items[i], *ctx = json_get(v, "context");
        KubeContext c = {.name = text(arena, json_get(v, "name")),
                         .cluster = text(arena, json_get(ctx, "cluster")),
                         .user = text(arena, json_get(ctx, "user")),
                         .ns = text(arena, json_get(ctx, "namespace"))};
        if (c.name.len) out->contexts[out->count++] = c;
    }
    return true;
}

Str kube_error_message(Arena *arena, Str body) {
    JsonValue *root = json_parse(arena, body, NULL);
    Str message = json_str(json_get(root, "message"), S(""));
    return kube_clean(arena, message.len ? message : str_trim(body), KUBE_MAX_MESSAGE);
}

const Str *kube_label(const KubeLabel *labels, u32 count, Str key) {
    for (u32 i = 0; i < count; i++)
        if (str_eq(labels[i].key, key)) return &labels[i].value;
    return NULL;
}

bool kube_selects(const KubeLabel *selector, u32 selector_count, const KubeLabel *labels,
                  u32 label_count) {
    if (!selector_count) return false;
    for (u32 i = 0; i < selector_count; i++) {
        const Str *v = kube_label(labels, label_count, selector[i].key);
        if (!v || !str_eq(*v, selector[i].value)) return false;
    }
    return true;
}

// --- copying ----------------------------------------------------------------------------------

static KubeLabel *copy_labels(Arena *a, const KubeLabel *src, u32 n) {
    if (!n) return NULL;
    KubeLabel *d = arena_alloc_n(a, KubeLabel, n);
    for (u32 i = 0; i < n; i++)
        d[i] = (KubeLabel){str_dup(a, src[i].key), str_dup(a, src[i].value)};
    return d;
}

void kube_object_copy(Arena *a, KubeObject *d, const KubeObject *s) {
    *d = *s;
    Str *strs[] = {&d->uid,           &d->name,          &d->ns,         &d->resource_version,
                   &d->phase,         &d->node,          &d->pod_ip,     &d->reason,
                   &d->schedule,      &d->service_type,  &d->cluster_ip, &d->kubelet,
                   &d->involved_kind, &d->involved_name, &d->event_type, &d->event_reason,
                   &d->message};
    for (u32 i = 0; i < ARRAY_LEN(strs); i++) *strs[i] = str_dup(a, *strs[i]);
    d->labels = copy_labels(a, s->labels, s->label_count);
    d->selector = copy_labels(a, s->selector, s->selector_count);
    d->template_labels = copy_labels(a, s->template_labels, s->template_label_count);
    if (s->owner_count) {
        d->owners = arena_alloc_n(a, KubeOwner, s->owner_count);
        for (u32 i = 0; i < s->owner_count; i++)
            d->owners[i] = (KubeOwner){str_dup(a, s->owners[i].kind), str_dup(a, s->owners[i].name),
                                       s->owners[i].controller};
    }
    if (s->condition_count) {
        d->conditions = arena_alloc_n(a, KubeCondition, s->condition_count);
        for (u32 i = 0; i < s->condition_count; i++) {
            const KubeCondition *c = &s->conditions[i];
            d->conditions[i] = (KubeCondition){str_dup(a, c->type), str_dup(a, c->status),
                                               str_dup(a, c->reason), str_dup(a, c->message)};
        }
    }
    if (s->container_count) {
        d->containers = arena_alloc_n(a, KubeContainer, s->container_count);
        for (u32 i = 0; i < s->container_count; i++) {
            const KubeContainer *c = &s->containers[i];
            d->containers[i] = *c;
            d->containers[i].name = str_dup(a, c->name);
            d->containers[i].image = str_dup(a, c->image);
            d->containers[i].reason = str_dup(a, c->reason);
            // state is one of three literals.
        }
    }
    if (s->port_count) {
        d->ports = arena_alloc_n(a, KubePort, s->port_count);
        for (u32 i = 0; i < s->port_count; i++) {
            d->ports[i] = s->ports[i];
            d->ports[i].name = str_dup(a, s->ports[i].name);
            d->ports[i].protocol = str_dup(a, s->ports[i].protocol);
        }
    }
    if (s->route_count) {
        d->routes = arena_alloc_n(a, KubeRoute, s->route_count);
        for (u32 i = 0; i < s->route_count; i++) {
            const KubeRoute *r = &s->routes[i];
            d->routes[i] = (KubeRoute){str_dup(a, r->host), str_dup(a, r->path),
                                       str_dup(a, r->service), r->port};
        }
    }
}

// --- the cluster ------------------------------------------------------------------------------

static void entry_free(KubeEntry *e) {
    arena_free(e->arena);
    free(e);
}

static KubeEntry *entry_new(const KubeObject *o) {
    KubeEntry *e = calloc(1, sizeof *e);
    ASSERT(e);
    e->arena = arena_new(KB(2));
    kube_object_copy(e->arena, &e->o, o);
    return e;
}

static int compare_key(Str ns_a, Str name_a, Str ns_b, Str name_b) {
    int c = str_cmp(ns_a, ns_b);
    return c ? c : str_cmp(name_a, name_b);
}

static int by_key(KubeEntry *const *a, KubeEntry *const *b) {
    return compare_key((*a)->o.ns, (*a)->o.name, (*b)->o.ns, (*b)->o.name);
}

// A stable sort by key (bottom-up merge), so that of a key listed twice the last stays last.
static void sort_entries(KubeEntry **items, usize n) {
    KubeEntry **tmp = malloc(MAX(n, 1) * sizeof *tmp);
    ASSERT(tmp);
    for (usize width = 1; width < n; width *= 2) {
        for (usize lo = 0; lo < n; lo += 2 * width) {
            usize mid = MIN(lo + width, n), hi = MIN(lo + 2 * width, n), i = lo, j = mid, k = lo;
            while (i < mid && j < hi)
                tmp[k++] = by_key(&items[j], &items[i]) < 0 ? items[j++] : items[i++];
            while (i < mid) tmp[k++] = items[i++];
            while (j < hi) tmp[k++] = items[j++];
        }
        memcpy(items, tmp, n * sizeof *items);
    }
    free(tmp);
}

// Where an object with this key is, or would go: *found says which.
static usize position(const KubeCluster *c, KubeKind kind, Str ns, Str name, bool *found) {
    usize lo = 0, hi = c->objects[kind].len;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2;
        const KubeEntry *e = c->objects[kind].items[mid];
        int cmp = compare_key(e->o.ns, e->o.name, ns, name);
        if (cmp == 0) {
            *found = true;
            return mid;
        }
        if (cmp < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    *found = false;
    return lo;
}

void kube_cluster_free(KubeCluster *c) {
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        for (usize i = 0; i < c->objects[k].len; i++) entry_free(c->objects[k].items[i]);
        array_free(&c->objects[k]);
    }
}

void kube_cluster_replace(KubeCluster *c, KubeKind kind, const KubeObject *items, u32 count) {
    for (usize i = 0; i < c->objects[kind].len; i++) entry_free(c->objects[kind].items[i]);
    array_clear(&c->objects[kind]);
    for (u32 i = 0; i < count; i++) array_push(&c->objects[kind], entry_new(&items[i]));
    sort_entries(c->objects[kind].items, c->objects[kind].len);
    // A list never holds the same key twice, but a hostile one may: keep the last of each.
    for (usize i = 1; i < c->objects[kind].len;) {
        KubeEntry *a = c->objects[kind].items[i - 1], *b = c->objects[kind].items[i];
        if (by_key(&a, &b) == 0) {
            entry_free(a);
            array_remove(&c->objects[kind], i - 1);
        } else {
            i++;
        }
    }
    c->generation++;
}

void kube_cluster_apply(KubeCluster *c, KubeKind kind, const KubeWatchEvent *ev) {
    if (ev->type == KUBE_WATCH_BOOKMARK || ev->type == KUBE_WATCH_ERROR) return;
    bool found;
    usize at = position(c, kind, ev->object.ns, ev->object.name, &found);
    if (ev->type == KUBE_WATCH_DELETED) {
        if (!found) return;
        entry_free(c->objects[kind].items[at]);
        array_remove(&c->objects[kind], at);
    } else if (found) {
        entry_free(c->objects[kind].items[at]);
        c->objects[kind].items[at] = entry_new(&ev->object);
    } else {
        array_push(&c->objects[kind], NULL);
        KubeEntry **items = c->objects[kind].items;
        memmove(items + at + 1, items + at, (c->objects[kind].len - 1 - at) * sizeof *items);
        items[at] = entry_new(&ev->object);
    }
    c->generation++;
}

KubeEntry *kube_cluster_find(KubeCluster *c, KubeKind kind, Str ns, Str name) {
    if ((u32)kind >= KUBE_KIND_COUNT) return NULL;
    bool found;
    usize at = position(c, kind, ns, name, &found);
    return found ? c->objects[kind].items[at] : NULL;
}
