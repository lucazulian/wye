// Everything kubectl and the Kubernetes API can send, and the graph built from it.
//  - every decoder on raw bytes, and on JSON assembled from the keys the API uses: never a
//    crash, every string it returns bounded and free of control characters;
//  - the cluster fed lists and watch events in any order stays sorted, without two objects of
//    one key;
//  - the topology over it: every card in its box, boxes in order, links between cards of one
//    box, never from a card to itself.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "kube/model.h"
#include "kube/topology.h"

#include <stdio.h>
#include <string.h>

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static void clean_text(Str s, usize max) {
    ASSERT(s.len <= max);
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        ASSERT(c >= 0x20 && c != 0x7f);
    }
}

static void check_object(const KubeObject *o) {
    clean_text(o->name, KUBE_MAX_TEXT);
    ASSERT(o->name.len > 0);
    clean_text(o->ns, KUBE_MAX_TEXT);
    clean_text(o->reason, KUBE_MAX_TEXT);
    clean_text(o->message, KUBE_MAX_MESSAGE);
    ASSERT(o->label_count <= KUBE_MAX_LABELS && o->selector_count <= KUBE_MAX_LABELS);
    ASSERT(o->owner_count <= KUBE_MAX_LIST && o->container_count <= KUBE_MAX_LIST);
    ASSERT(o->port_count <= KUBE_MAX_LIST && o->route_count <= KUBE_MAX_LIST);
    ASSERT(o->condition_count <= KUBE_MAX_LIST);
    ASSERT(o->desired >= 0 && o->ready >= 0);
    for (u32 i = 0; i < o->label_count; i++) {
        clean_text(o->labels[i].key, KUBE_MAX_TEXT);
        clean_text(o->labels[i].value, KUBE_MAX_TEXT);
    }
    for (u32 i = 0; i < o->container_count; i++) clean_text(o->containers[i].image, KUBE_MAX_TEXT);
}

// --- JSON from the bytes ------------------------------------------------------------------

static const char *const k_names[] = {"a", "b", "web", "api", "db", "x"};
static const char *const k_values[] = {"web", "api", "1", "", "Running", "CrashLoopBackOff"};
static const char *const k_kinds[] = {"ReplicaSet",  "Deployment", "Job",  "CronJob",
                                      "StatefulSet", "Pod",        "Thing"};

static void put_str(ByteBuf *b, const char *s) {
    array_push(b, '"');
    array_append(b, (const u8 *)s, strlen(s));
    array_push(b, '"');
}

static void put_raw(ByteBuf *b, const char *s) {
    array_append(b, (const u8 *)s, strlen(s));
}

static void put_labels(ByteBuf *b, Bytes *in) {
    put_raw(b, "{");
    u32 n = next(in) % 4;
    for (u32 i = 0; i < n; i++) {
        if (i) put_raw(b, ",");
        put_str(b, i % 2 ? "tier" : "app");
        put_raw(b, ":");
        put_str(b, k_values[next(in) % ARRAY_LEN(k_values)]);
    }
    put_raw(b, "}");
}

// An object of the API's shape whose values come from the bytes.
static void put_object(ByteBuf *b, Bytes *in) {
    char num[32];
    put_raw(b, "{\"metadata\":{\"name\":");
    put_str(b, k_names[next(in) % ARRAY_LEN(k_names)]);
    put_raw(b, ",\"namespace\":");
    put_str(b, next(in) % 2 ? "ns" : "kube-system");
    put_raw(b, ",\"labels\":");
    put_labels(b, in);
    if (next(in) % 2) {
        put_raw(b, ",\"ownerReferences\":[{\"kind\":");
        put_str(b, k_kinds[next(in) % ARRAY_LEN(k_kinds)]);
        put_raw(b, ",\"name\":");
        put_str(b, k_names[next(in) % ARRAY_LEN(k_names)]);
        put_raw(b, ",\"controller\":true}]");
    }
    put_raw(b, "},\"spec\":{\"selector\":");
    if (next(in) % 2) {
        put_labels(b, in);
    } else {
        put_raw(b, "{\"matchLabels\":");
        put_labels(b, in);
        put_raw(b, "}");
    }
    snprintf(num, sizeof num, "%d", (int)(i8)next(in));
    put_raw(b, ",\"replicas\":");
    put_raw(b, num);
    put_raw(b, ",\"template\":{\"metadata\":{\"labels\":");
    put_labels(b, in);
    put_raw(b, "}},\"rules\":[{\"http\":{\"paths\":[{\"backend\":{\"service\":{\"name\":");
    put_str(b, k_names[next(in) % ARRAY_LEN(k_names)]);
    put_raw(b, "}}}]}}],\"containers\":[{\"name\":\"app\",\"image\":\"i\"}]},");
    put_raw(b, "\"status\":{\"phase\":");
    put_str(b, k_values[next(in) % ARRAY_LEN(k_values)]);
    snprintf(num, sizeof num, "%d", (int)(i8)next(in));
    put_raw(b, ",\"readyReplicas\":");
    put_raw(b, num);
    put_raw(b, ",\"containerStatuses\":[{\"name\":\"app\",\"ready\":");
    put_raw(b, next(in) % 2 ? "true" : "false");
    put_raw(b, ",\"state\":{\"waiting\":{\"reason\":");
    put_str(b, k_values[next(in) % ARRAY_LEN(k_values)]);
    put_raw(b, "}}}]}}");
}

static void check_topology(const KubeTopology *t) {
    u32 at = 0;
    for (u32 b = 0; b < t->box_count; b++) {
        ASSERT(t->boxes[b].card_count > 0);
        if (b) ASSERT(str_cmp(t->boxes[b - 1].ns, t->boxes[b].ns) < 0);
        for (u32 k = 0; k < t->boxes[b].card_count; k++, at++) {
            ASSERT(t->cards[at].box == b);
            ASSERT(str_eq(t->cards[at].entry->o.ns, t->boxes[b].ns));
        }
    }
    ASSERT(at == t->card_count);
    for (u32 i = 0; i < t->link_count; i++) {
        const KubeLink *l = &t->links[i];
        ASSERT(l->from < t->card_count && l->to < t->card_count && l->from != l->to);
        ASSERT(t->cards[l->from].box == t->cards[l->to].box);
    }
}

static void check_cluster(const KubeCluster *c) {
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        for (usize i = 1; i < c->objects[k].len; i++) {
            const KubeObject *a = &c->objects[k].items[i - 1]->o, *b = &c->objects[k].items[i]->o;
            int cmp = str_cmp(a->ns, b->ns);
            ASSERT(cmp < 0 || (cmp == 0 && str_cmp(a->name, b->name) < 0));
        }
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(KB(64));
    Str raw = {(const char *)data, size};
    KubeKind kind = (KubeKind)(size ? data[0] % KUBE_KIND_COUNT : 0);

    // Raw bytes into every decoder.
    KubeList list;
    if (kube_decode_list(a, raw, kind, &list, NULL))
        for (u32 i = 0; i < list.count; i++) check_object(&list.items[i]);
    KubeWatchEvent ev;
    if (kube_decode_watch_event(a, raw, kind, &ev, NULL) && ev.type <= KUBE_WATCH_DELETED)
        check_object(&ev.object);
    KubeConfig config;
    if (kube_decode_config(a, raw, &config, NULL))
        for (u32 i = 0; i < config.count; i++) clean_text(config.contexts[i].name, KUBE_MAX_TEXT);
    clean_text(kube_error_message(a, raw), KUBE_MAX_MESSAGE);
    kube_parse_time(raw);

    // A cluster built from objects of the API's shape, by lists and events.
    KubeCluster cluster = {0};
    Bytes in = {data, size, 0};
    while (in.at < in.n) {
        u8 op = next(&in);
        KubeKind k = (KubeKind)(next(&in) % KUBE_KIND_COUNT);
        ByteBuf json = {0};
        ArenaMark mark = arena_mark(a);
        if (op % 3 == 0) {
            put_raw(&json, "{\"items\":[");
            u32 n = next(&in) % 5;
            for (u32 i = 0; i < n; i++) {
                if (i) put_raw(&json, ",");
                put_object(&json, &in);
            }
            put_raw(&json, "]}");
            Str text = {(const char *)json.items, json.len};
            if (kube_decode_list(a, text, k, &list, NULL)) {
                for (u32 i = 0; i < list.count; i++) check_object(&list.items[i]);
                kube_cluster_replace(&cluster, k, list.items, list.count);
            }
        } else {
            static const char *const k_types[] = {"ADDED", "MODIFIED", "DELETED"};
            put_raw(&json, "{\"type\":");
            put_str(&json, k_types[op % 3]);
            put_raw(&json, ",\"object\":");
            put_object(&json, &in);
            put_raw(&json, "}");
            Str text = {(const char *)json.items, json.len};
            if (kube_decode_watch_event(a, text, k, &ev, NULL)) {
                check_object(&ev.object);
                kube_cluster_apply(&cluster, k, &ev);
            }
        }
        array_free(&json);
        check_cluster(&cluster);
        KubeTopology t;
        kube_topology_build(a, &cluster, next(&in) % 2, &t);
        check_topology(&t);
        for (u32 i = 0; i < t.card_count; i++) {
            const KubeEntry **pods;
            kube_card_pods(a, &cluster, t.cards[i].entry, &pods);
        }
        arena_reset_to(mark);
    }
    kube_cluster_free(&cluster);
    arena_free(a);
    return 0;
}
