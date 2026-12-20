#include "kube/topology.h"

#include "base/array.h"

#include <stdlib.h>
#include <string.h>

// A pod that waits or ended with one of these is failing, and so is its card.
static const char *const k_failing_reasons[] = {
    "CrashLoopBackOff",
    "ImagePullBackOff",
    "ErrImagePull",
    "InvalidImageName",
    "CreateContainerConfigError",
    "CreateContainerError",
    "RunContainerError",
    "OOMKilled",
    "Error",
    "ContainerCannotRun",
    "DeadlineExceeded",
    "Evicted",
};

// The kinds that are cards, in the order a box lists them.
static const KubeKind k_card_kinds[] = {
    KUBE_INGRESS, KUBE_SERVICE, KUBE_DEPLOYMENT, KUBE_STATEFULSET, KUBE_DAEMONSET,
    KUBE_CRONJOB, KUBE_JOB,     KUBE_REPLICASET, KUBE_POD,
};

const char *kube_health_name(KubeHealth h) {
    static const char *const k_names[] = {"ok", "warning", "failing", "idle"};
    return (u32)h < ARRAY_LEN(k_names) ? k_names[h] : "?";
}

bool kube_system_namespace(Str ns) {
    return str_eq(ns, S("kube-system")) || str_eq(ns, S("kube-public")) ||
           str_eq(ns, S("kube-node-lease"));
}

static bool failing_reason(Str reason) {
    for (u32 i = 0; i < ARRAY_LEN(k_failing_reasons); i++)
        if (str_eq(reason, str_from_cstr(k_failing_reasons[i]))) return true;
    return false;
}

static const KubeOwner *controller(const KubeObject *o) {
    for (u32 i = 0; i < o->owner_count; i++)
        if (o->owners[i].controller) return &o->owners[i];
    return NULL;
}

// The object a controller owner names, in the owned object's namespace; NULL when it is of a
// kind not followed here or not known.
static const KubeEntry *owner_entry(KubeCluster *c, const KubeObject *o) {
    const KubeOwner *own = controller(o);
    KubeKind kind;
    if (!own || !kube_kind_parse(own->kind, &kind)) return NULL;
    return kube_cluster_find(c, kind, o->ns, own->name);
}

const KubeEntry *kube_pod_owner(KubeCluster *c, const KubeEntry *pod) {
    const KubeEntry *owner = owner_entry(c, &pod->o);
    if (!owner) return pod;
    // A ReplicaSet's Deployment, a Job's CronJob: one step further, when there is one.
    if (owner->o.kind == KUBE_REPLICASET || owner->o.kind == KUBE_JOB) {
        const KubeEntry *top = owner_entry(c, &owner->o);
        if (top) return top;
    }
    return owner;
}

static bool is_card(KubeCluster *c, const KubeEntry *e) {
    switch (e->o.kind) {
    case KUBE_POD:
        return kube_pod_owner(c, e) == e;
    case KUBE_JOB:
    case KUBE_REPLICASET: {
        const KubeEntry *owner = owner_entry(c, &e->o);
        return !owner;
    }
    default:
        return true;
    }
}

static u32 kind_rank(KubeKind kind) {
    for (u32 i = 0; i < ARRAY_LEN(k_card_kinds); i++)
        if (k_card_kinds[i] == kind) return i;
    return ARRAY_LEN(k_card_kinds);
}

static int by_card(const void *a, const void *b) {
    const KubeCard *x = a, *y = b;
    int c = str_cmp(x->entry->o.ns, y->entry->o.ns);
    if (c) return c;
    u32 rx = kind_rank(x->entry->o.kind), ry = kind_rank(y->entry->o.kind);
    if (rx != ry) return rx < ry ? -1 : 1;
    return str_cmp(x->entry->o.name, y->entry->o.name);
}

typedef struct CardRef {
    const KubeEntry *entry;
    u32 card;
} CardRef;

static int by_entry(const void *a, const void *b) {
    const KubeEntry *x = ((const CardRef *)a)->entry, *y = ((const CardRef *)b)->entry;
    return x < y ? -1 : x > y;
}

static i64 find_card(const CardRef *refs, u32 n, const KubeEntry *e) {
    if (!n) return -1; // no cards, and refs is NULL
    CardRef key = {e, 0};
    const CardRef *r = bsearch(&key, refs, n, sizeof key, by_entry);
    return r ? (i64)r->card : -1;
}

static bool pod_ready(const KubeObject *pod) {
    if (!str_eq(pod->phase, S("Running")) || !pod->container_count) return false;
    for (u32 i = 0; i < pod->container_count; i++)
        if (!pod->containers[i].ready) return false;
    return true;
}

static bool pod_failing(const KubeObject *pod) {
    return str_eq(pod->phase, S("Failed")) || failing_reason(pod->reason);
}

static bool job_failed(const KubeObject *job) {
    for (u32 i = 0; i < job->condition_count; i++)
        if (str_eq(job->conditions[i].type, S("Failed")) &&
            str_eq(job->conditions[i].status, S("True")))
            return true;
    return false;
}

// A workload's health from its counts, once its pods were seen.
static void workload_health(KubeCard *card) {
    const KubeObject *o = &card->entry->o;
    if (card->health == KUBE_HEALTH_FAILING) return; // a pod said so
    switch (o->kind) {
    case KUBE_POD:
        if (str_eq(o->phase, S("Succeeded")))
            card->health = KUBE_HEALTH_IDLE;
        else if (card->ready < card->desired)
            card->health = KUBE_HEALTH_WARNING;
        return;
    case KUBE_JOB:
        if (job_failed(o)) {
            card->health = KUBE_HEALTH_FAILING;
            card->reason = S("the job failed");
        } else if (o->succeeded >= o->desired) {
            card->health = KUBE_HEALTH_IDLE;
        } else {
            card->health = KUBE_HEALTH_WARNING;
        }
        return;
    case KUBE_CRONJOB:
        card->health = o->suspended || !o->available ? KUBE_HEALTH_IDLE : KUBE_HEALTH_OK;
        return;
    default:
        if (card->desired == 0)
            card->health = KUBE_HEALTH_IDLE;
        else if (card->ready < card->desired)
            card->health = KUBE_HEALTH_WARNING;
        return;
    }
}

typedef Array(KubeLink) LinkArray;

static void add_link(LinkArray *links, u32 from, u32 to) {
    for (usize i = 0; i < links->len; i++)
        if (links->items[i].from == from && links->items[i].to == to) return;
    KubeLink l = {from, to};
    array_push(links, l);
}

void kube_topology_build(Arena *arena, KubeCluster *c, bool system_namespaces, KubeTopology *out) {
    *out = (KubeTopology){0};
    Array(KubeCard) cards = {0};
    for (u32 k = 0; k < ARRAY_LEN(k_card_kinds); k++) {
        KubeKind kind = k_card_kinds[k];
        for (usize i = 0; i < c->objects[kind].len; i++) {
            const KubeEntry *e = c->objects[kind].items[i];
            if (!system_namespaces && kube_system_namespace(e->o.ns)) continue;
            if (!is_card(c, e)) continue;
            KubeCard card = {.entry = e,
                             .desired = e->o.kind == KUBE_POD ? 1 : e->o.desired,
                             .ready = e->o.ready};
            array_push(&cards, card);
        }
    }
    if (cards.len) qsort(cards.items, cards.len, sizeof *cards.items, by_card);
    u32 n = (u32)cards.len;
    out->cards = n ? arena_alloc_n(arena, KubeCard, n) : NULL;
    if (n) memcpy(out->cards, cards.items, n * sizeof *cards.items);
    out->card_count = n;
    array_free(&cards);

    // Boxes, one per namespace in the order of the cards.
    out->boxes = n ? arena_alloc_n(arena, KubeBox, n) : NULL;
    for (u32 i = 0; i < n; i++) {
        Str ns = out->cards[i].entry->o.ns;
        if (!out->box_count || !str_eq(out->boxes[out->box_count - 1].ns, ns))
            out->boxes[out->box_count++] = (KubeBox){.ns = ns};
        out->cards[i].box = out->box_count - 1;
        out->boxes[out->box_count - 1].card_count++;
    }

    // Pods into their cards.
    CardRef *refs = n ? malloc(n * sizeof *refs) : NULL;
    for (u32 i = 0; i < n; i++) refs[i] = (CardRef){out->cards[i].entry, i};
    if (n) qsort(refs, n, sizeof *refs, by_entry);
    for (usize i = 0; i < c->objects[KUBE_POD].len; i++) {
        const KubeEntry *pod = c->objects[KUBE_POD].items[i];
        i64 at = find_card(refs, n, kube_pod_owner(c, pod));
        if (at < 0) continue;
        KubeCard *card = &out->cards[at];
        card->pods++;
        for (u32 k = 0; k < pod->o.container_count; k++)
            card->restarts += pod->o.containers[k].restarts;
        if (card->entry == pod && pod_ready(&pod->o)) card->ready = 1;
        if (pod_failing(&pod->o) && card->health != KUBE_HEALTH_FAILING) {
            card->health = KUBE_HEALTH_FAILING;
            card->reason = pod->o.reason.len ? pod->o.reason : pod->o.phase;
        } else if (!card->reason.len && pod->o.reason.len) {
            card->reason = pod->o.reason;
        }
    }
    free(refs);

    // Links, inside each box.
    LinkArray links = {0};
    u32 first = 0;
    for (u32 b = 0; b < out->box_count; b++) {
        u32 end = first + out->boxes[b].card_count;
        for (u32 i = first; i < end; i++) {
            KubeCard *from = &out->cards[i];
            const KubeObject *o = &from->entry->o;
            if (o->kind == KUBE_SERVICE) {
                from->desired = o->selector_count ? 1 : 0;
                for (u32 k = first; k < end; k++) {
                    const KubeObject *w = &out->cards[k].entry->o;
                    bool pod = w->kind == KUBE_POD;
                    if (w->kind == KUBE_SERVICE || w->kind == KUBE_INGRESS) continue;
                    if (kube_selects(o->selector, o->selector_count,
                                     pod ? w->labels : w->template_labels,
                                     pod ? w->label_count : w->template_label_count)) {
                        add_link(&links, i, k);
                        from->ready++;
                    }
                }
                from->health = !o->selector_count ? KUBE_HEALTH_IDLE
                               : from->ready      ? KUBE_HEALTH_OK
                                                  : KUBE_HEALTH_FAILING;
                if (o->selector_count && !from->ready) from->reason = S("selects no pods");
            } else if (o->kind == KUBE_INGRESS) {
                u32 missing = 0;
                for (u32 r = 0; r < o->route_count; r++) {
                    bool found = false;
                    for (u32 k = first; k < end && !found; k++) {
                        const KubeObject *s = &out->cards[k].entry->o;
                        if (s->kind != KUBE_SERVICE || !str_eq(s->name, o->routes[r].service))
                            continue;
                        add_link(&links, i, k);
                        found = true;
                    }
                    if (!found) missing++;
                }
                from->desired = (i32)o->route_count;
                from->ready = (i32)(o->route_count - missing);
                from->health = missing ? KUBE_HEALTH_FAILING : KUBE_HEALTH_OK;
                if (missing) from->reason = S("names a missing service");
            } else {
                workload_health(from);
            }
        }
        first = end;
    }
    out->link_count = (u32)links.len;
    out->links = links.len ? arena_alloc_n(arena, KubeLink, links.len) : NULL;
    if (links.len) memcpy(out->links, links.items, links.len * sizeof *links.items);
    array_free(&links);
}

static int by_entry_name(const void *a, const void *b) {
    const KubeEntry *x = *(const KubeEntry *const *)a, *y = *(const KubeEntry *const *)b;
    return str_cmp(x->o.name, y->o.name);
}

u32 kube_card_pods(Arena *arena, KubeCluster *c, const KubeEntry *owner, const KubeEntry ***out) {
    Array(const KubeEntry *) pods = {0};
    for (usize i = 0; i < c->objects[KUBE_POD].len; i++) {
        const KubeEntry *pod = c->objects[KUBE_POD].items[i];
        if (!str_eq(pod->o.ns, owner->o.ns)) continue;
        bool its = owner->o.kind == KUBE_SERVICE
                       ? kube_selects(owner->o.selector, owner->o.selector_count, pod->o.labels,
                                      pod->o.label_count)
                       : kube_pod_owner(c, pod) == owner;
        if (its) array_push(&pods, pod);
    }
    u32 n = (u32)pods.len;
    *out = n ? arena_alloc_n(arena, const KubeEntry *, n) : NULL;
    if (n) {
        qsort(pods.items, n, sizeof *pods.items, by_entry_name);
        memcpy(*out, pods.items, n * sizeof *pods.items);
    }
    array_free(&pods);
    return n;
}
