// Kubernetes: the decoders, the cluster, the topology over tests/data/kube/demo.json, and the
// engine against tests/fake_kube.c run as kubectl.
#include "test.h"

#include "base/arena.h"
#include "base/json.h"
#include "base/str.h"
#include "kube/engine.h"
#include "kube/model.h"
#include "kube/topology.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static KubeObject decode(Arena *a, KubeKind kind, const char *json) {
    KubeObject o;
    JsonValue *v = json_parse(a, str_from_cstr(json), NULL);
    bool ok = kube_decode_object(a, v, kind, &o, NULL);
    CHECK(ok);
    return o;
}

TEST(kube_decode_pod_with_a_waiting_container) {
    Arena *a = arena_new(KB(16));
    KubeObject o = decode(
        a, KUBE_POD,
        "{\"metadata\":{\"name\":\"backend-1\",\"namespace\":\"shop\",\"uid\":\"u1\","
        "\"creationTimestamp\":\"2026-12-01T10:00:00Z\",\"labels\":{\"app\":\"backend\"},"
        "\"ownerReferences\":[{\"kind\":\"ReplicaSet\",\"name\":\"backend-7c\",\"controller\":true}"
        "]},"
        "\"spec\":{\"nodeName\":\"node-1\",\"containers\":[{\"name\":\"app\",\"image\":\"b:1\"},"
        "{\"name\":\"side\",\"image\":\"s:2\"}]},"
        "\"status\":{\"phase\":\"Running\",\"podIP\":\"10.0.0.5\",\"containerStatuses\":["
        "{\"name\":\"side\",\"ready\":true,\"restartCount\":0,\"state\":{\"running\":{}}},"
        "{\"name\":\"app\",\"ready\":false,\"restartCount\":7,"
        "\"state\":{\"waiting\":{\"reason\":\"CrashLoopBackOff\"}}}]}}");
    CHECK_STR(o.name, S("backend-1"));
    CHECK_STR(o.ns, S("shop"));
    CHECK_EQ(o.created, 1796119200);
    CHECK_EQ(o.owner_count, 1);
    CHECK_STR(o.owners[0].kind, S("ReplicaSet"));
    CHECK(o.owners[0].controller);
    CHECK_EQ(o.container_count, 2);
    CHECK_EQ(o.containers[0].restarts, 7);
    CHECK(!o.containers[0].ready);
    CHECK(o.containers[1].ready);
    CHECK_STR(o.containers[0].state, S("waiting"));
    CHECK_STR(o.reason, S("CrashLoopBackOff"));
    CHECK_STR(o.node, S("node-1"));
    CHECK_STR(o.pod_ip, S("10.0.0.5"));
    CHECK(!o.deleting);
    arena_free(a);
}

TEST(kube_decode_workloads) {
    Arena *a = arena_new(KB(16));
    // No replicas: the API's default of one.
    KubeObject d =
        decode(a, KUBE_DEPLOYMENT,
               "{\"metadata\":{\"name\":\"web\"},\"spec\":{\"selector\":{\"matchLabels\":"
               "{\"app\":\"web\"}},\"template\":{\"metadata\":{\"labels\":{\"app\":"
               "\"web\",\"tier\":\"front\"}},\"spec\":{\"containers\":[{\"name\":\"w\","
               "\"image\":\"nginx:1.27\"}]}}},\"status\":{\"readyReplicas\":1}}");
    CHECK_EQ(d.desired, 1);
    CHECK_EQ(d.ready, 1);
    CHECK_EQ(d.selector_count, 1);
    CHECK_EQ(d.template_label_count, 2);
    CHECK_STR(d.containers[0].image, S("nginx:1.27"));
    KubeObject ds = decode(a, KUBE_DAEMONSET,
                           "{\"metadata\":{\"name\":\"agent\"},\"status\":{"
                           "\"desiredNumberScheduled\":3,\"numberReady\":2}}");
    CHECK_EQ(ds.desired, 3);
    CHECK_EQ(ds.ready, 2);
    KubeObject job = decode(a, KUBE_JOB,
                            "{\"metadata\":{\"name\":\"j\"},\"spec\":{\"completions\":2},"
                            "\"status\":{\"succeeded\":1,\"failed\":3,\"active\":1}}");
    CHECK_EQ(job.desired, 2);
    CHECK_EQ(job.succeeded, 1);
    CHECK_EQ(job.failed, 3);
    KubeObject cj = decode(a, KUBE_CRONJOB,
                           "{\"metadata\":{\"name\":\"c\"},\"spec\":{\"schedule\":\"0 2 * * *\","
                           "\"suspend\":true},\"status\":{\"active\":[{},{}]}}");
    CHECK_STR(cj.schedule, S("0 2 * * *"));
    CHECK(cj.suspended);
    CHECK_EQ(cj.available, 2);
    // A count that is not a whole number in range is 0.
    KubeObject bad = decode(a, KUBE_DEPLOYMENT,
                            "{\"metadata\":{\"name\":\"x\"},\"spec\":{\"replicas\":-4},"
                            "\"status\":{\"readyReplicas\":\"3\"}}");
    CHECK_EQ(bad.desired, 0);
    CHECK_EQ(bad.ready, 0);
    arena_free(a);
}

TEST(kube_decode_service_ingress_node_event) {
    Arena *a = arena_new(KB(16));
    KubeObject s =
        decode(a, KUBE_SERVICE,
               "{\"metadata\":{\"name\":\"api\"},\"spec\":{\"type\":\"ClusterIP\","
               "\"clusterIP\":\"10.96.0.1\",\"selector\":{\"app\":\"api\"},\"ports\":["
               "{\"port\":80,\"targetPort\":\"http\",\"protocol\":\"TCP\"},"
               "{\"name\":\"m\",\"port\":9090,\"targetPort\":9091,\"nodePort\":30001}]}}");
    CHECK_EQ(s.port_count, 2);
    CHECK_STR(s.ports[0].name, S("http")); // a target named, not numbered
    CHECK_EQ(s.ports[0].target, 0);
    CHECK_EQ(s.ports[1].target, 9091);
    CHECK_EQ(s.ports[1].node_port, 30001);
    CHECK_STR(s.cluster_ip, S("10.96.0.1"));
    KubeObject i = decode(
        a, KUBE_INGRESS,
        "{\"metadata\":{\"name\":\"in\"},\"spec\":{\"defaultBackend\":{\"service\":{\"name\":"
        "\"fallback\",\"port\":{\"number\":81}}},\"rules\":[{\"host\":\"a.example\",\"http\":"
        "{\"paths\":[{\"path\":\"/\",\"backend\":{\"service\":{\"name\":\"web\",\"port\":"
        "{\"number\":80}}}},{\"path\":\"/x\",\"backend\":{\"resource\":{}}}]}}]}}");
    CHECK_EQ(i.route_count, 2);
    CHECK_STR(i.routes[0].service, S("fallback"));
    CHECK_STR(i.routes[1].host, S("a.example"));
    CHECK_EQ(i.routes[1].port, 80);
    KubeObject n =
        decode(a, KUBE_NODE,
               "{\"metadata\":{\"name\":\"n1\"},\"status\":{\"conditions\":[{\"type\":"
               "\"Ready\",\"status\":\"True\"}],\"nodeInfo\":{\"kubeletVersion\":\"v1.31\"}}}");
    CHECK(n.node_ready);
    CHECK_STR(n.kubelet, S("v1.31"));
    KubeObject e = decode(a, KUBE_EVENT,
                          "{\"metadata\":{\"name\":\"e1\",\"creationTimestamp\":"
                          "\"2026-12-01T10:00:00Z\"},\"involvedObject\":{\"kind\":\"Pod\",\"name\":"
                          "\"p\"},\"type\":\"Warning\",\"reason\":\"BackOff\",\"message\":"
                          "\"a\\nb\",\"count\":3}");
    CHECK_STR(e.involved_kind, S("Pod"));
    CHECK_STR(e.message, S("a b"));
    CHECK_EQ(e.count, 3);
    CHECK_EQ(e.last_seen, e.created); // no time of its own
    arena_free(a);
}

TEST(kube_decode_refuses_what_is_not_an_object) {
    Arena *a = arena_new(KB(4));
    KubeObject o;
    Str why = {0};
    CHECK(!kube_decode_object(a, json_parse(a, S("[1]"), NULL), KUBE_POD, &o, &why));
    CHECK(why.len > 0);
    CHECK(!kube_decode_object(a, json_parse(a, S("{\"metadata\":{}}"), NULL), KUBE_POD, &o, NULL));
    CHECK(!kube_decode_object(a, NULL, KUBE_POD, &o, NULL));
    arena_free(a);
}

TEST(kube_decode_list_and_watch_events) {
    Arena *a = arena_new(KB(16));
    KubeList list;
    CHECK(kube_decode_list(a,
                           S("{\"metadata\":{\"resourceVersion\":\"42\"},\"items\":["
                             "{\"metadata\":{\"name\":\"a\"}},{\"metadata\":{}},"
                             "{\"metadata\":{\"name\":\"b\"}}]}"),
                           KUBE_NAMESPACE, &list, NULL));
    CHECK_EQ(list.count, 2); // the one without a name is left out
    CHECK_STR(list.resource_version, S("42"));
    CHECK(!kube_decode_list(a, S("{\"items\":{}}"), KUBE_POD, &list, NULL));
    CHECK(!kube_decode_list(a, S("not json"), KUBE_POD, &list, NULL));
    KubeWatchEvent ev;
    CHECK(kube_decode_watch_event(
        a,
        S("{\"type\":\"DELETED\",\"object\":{\"metadata\":{\"name\":\"p\",\"namespace\":\"n\","
          "\"resourceVersion\":\"43\"}}}"),
        KUBE_POD, &ev, NULL));
    CHECK_EQ(ev.type, KUBE_WATCH_DELETED);
    CHECK_STR(ev.object.resource_version, S("43"));
    CHECK(kube_decode_watch_event(
        a, S("{\"type\":\"BOOKMARK\",\"object\":{\"metadata\":{\"resourceVersion\":\"50\"}}}"),
        KUBE_POD, &ev, NULL));
    CHECK_EQ(ev.type, KUBE_WATCH_BOOKMARK);
    CHECK_STR(ev.object.resource_version, S("50"));
    CHECK(kube_decode_watch_event(
        a, S("{\"type\":\"ERROR\",\"object\":{\"code\":410,\"message\":\"too old\"}}"), KUBE_POD,
        &ev, NULL));
    CHECK_EQ(ev.type, KUBE_WATCH_ERROR);
    CHECK_EQ(ev.code, 410);
    CHECK(!kube_decode_watch_event(a, S("{\"type\":\"SOMETHING\"}"), KUBE_POD, &ev, NULL));
    arena_free(a);
}

TEST(kube_decode_config_contexts) {
    Arena *a = arena_new(KB(4));
    KubeConfig c;
    CHECK(kube_decode_config(
        a,
        S("{\"current-context\":\"dev\",\"contexts\":[{\"name\":\"dev\",\"context\":{\"cluster\":"
          "\"c1\",\"user\":\"u1\",\"namespace\":\"shop\"}},{\"context\":{}},{\"name\":\"prod\"}]}"),
        &c, NULL));
    CHECK_EQ(c.count, 2);
    CHECK_STR(c.current, S("dev"));
    CHECK_STR(c.contexts[0].ns, S("shop"));
    CHECK_STR(c.contexts[1].name, S("prod"));
    CHECK(!kube_decode_config(a, S("[]"), &c, NULL));
    arena_free(a);
}

TEST(kube_text_time_and_selectors) {
    Arena *a = arena_new(KB(4));
    CHECK_STR(kube_clean(a,
                         S("a\tb\x01"
                           "c\xc2\x85"
                           "d"),
                         0),
              S("a bcd"));
    CHECK_STR(kube_clean(a, S("h\xc3\xa9llo"), 2), S("h")); // never half a character
    CHECK_EQ(kube_parse_time(S("1970-01-01T00:00:00Z")), 0);
    CHECK_EQ(kube_parse_time(S("2026-12-01T10:00:00.123456Z")), 1796119200);
    CHECK_EQ(kube_parse_time(S("2026-13-01T10:00:00Z")), 0);
    CHECK_EQ(kube_parse_time(S("yesterday")), 0);
    KubeLabel labels[] = {{S("app"), S("web")}, {S("tier"), S("front")}};
    KubeLabel sel[] = {{S("app"), S("web")}};
    KubeLabel other[] = {{S("app"), S("api")}};
    CHECK(kube_selects(sel, 1, labels, 2));
    CHECK(!kube_selects(other, 1, labels, 2));
    CHECK(!kube_selects(sel, 0, labels, 2)); // an empty selector selects nothing
    CHECK(kube_label(labels, 2, S("tier")) != NULL);
    CHECK(kube_label(labels, 2, S("x")) == NULL);
    KubeKind k;
    CHECK(kube_kind_parse(S("StatefulSet"), &k) && k == KUBE_STATEFULSET);
    CHECK(!kube_kind_parse(S("Secret"), &k));
    arena_free(a);
}

TEST(kube_cluster_keeps_the_last_of_a_key_listed_many_times) {
    KubeCluster c = {0};
    // Enough of them that a sort which is not stable mixes their order.
    static const char *const phases[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    KubeObject items[300];
    u32 n = 0;
    for (u32 i = 0; i < 100; i++) {
        items[n++] = (KubeObject){.kind = KUBE_POD, .name = S("z"), .ns = S("a")};
        items[n++] = (KubeObject){
            .kind = KUBE_POD, .name = S("p"), .ns = S("x"), .phase = str_from_cstr(phases[i % 10])};
        items[n++] = (KubeObject){.kind = KUBE_POD, .name = S("a"), .ns = S("b")};
    }
    items[n - 2].phase = S("last");
    kube_cluster_replace(&c, KUBE_POD, items, n);
    CHECK_EQ(c.objects[KUBE_POD].len, 3);
    KubeEntry *p = kube_cluster_find(&c, KUBE_POD, S("x"), S("p"));
    CHECK(p && str_eq(p->o.phase, S("last")));
    kube_cluster_free(&c);
}

TEST(kube_cluster_follows_lists_and_events) {
    Arena *a = arena_new(KB(16));
    KubeCluster c = {0};
    KubeObject items[3] = {
        {.kind = KUBE_POD, .name = S("b"), .ns = S("x")},
        {.kind = KUBE_POD, .name = S("a"), .ns = S("y")},
        {.kind = KUBE_POD, .name = S("b"), .ns = S("x"), .phase = S("Running")},
    };
    kube_cluster_replace(&c, KUBE_POD, items, 3);
    CHECK_EQ(c.objects[KUBE_POD].len, 2); // the same key twice: the last one stays
    KubeEntry *b = kube_cluster_find(&c, KUBE_POD, S("x"), S("b"));
    CHECK(b && str_eq(b->o.phase, S("Running")));
    KubeWatchEvent ev = {.type = KUBE_WATCH_ADDED,
                         .object = {.kind = KUBE_POD, .name = S("c"), .ns = S("x")}};
    u64 gen = c.generation;
    kube_cluster_apply(&c, KUBE_POD, &ev);
    CHECK(c.generation > gen);
    CHECK_EQ(c.objects[KUBE_POD].len, 3);
    CHECK_STR(c.objects[KUBE_POD].items[1]->o.name, S("c")); // in order: x/b, x/c, y/a
    ev.type = KUBE_WATCH_MODIFIED;
    ev.object.phase = S("Pending");
    kube_cluster_apply(&c, KUBE_POD, &ev);
    CHECK_STR(kube_cluster_find(&c, KUBE_POD, S("x"), S("c"))->o.phase, S("Pending"));
    ev.type = KUBE_WATCH_DELETED;
    kube_cluster_apply(&c, KUBE_POD, &ev);
    CHECK(!kube_cluster_find(&c, KUBE_POD, S("x"), S("c")));
    gen = c.generation;
    ev.type = KUBE_WATCH_BOOKMARK;
    kube_cluster_apply(&c, KUBE_POD, &ev);
    CHECK_EQ(c.generation, gen);
    kube_cluster_free(&c);
    arena_free(a);
}

// The demo scenario's objects in a cluster, as the engine would have listed them.
static void load_demo(Arena *a, KubeCluster *c) {
    Str text = {0};
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/kube/demo.json", WYE_SOURCE_DIR);
    CHECK(os_read_file(a, path, &text));
    JsonValue *root = json_parse(a, text, NULL);
    const JsonValue *objects = json_get(root, "objects");
    for (u32 k = 0; k < KUBE_KIND_COUNT; k++) {
        KubeObject items[64];
        u32 n = 0;
        for (u32 i = 0; objects && i < objects->item_count && n < 64; i++) {
            const JsonValue *o = objects->items[i];
            if (!str_eq(json_str(json_get(o, "kind"), S("")),
                        str_from_cstr(kube_kind_name((KubeKind)k))))
                continue;
            if (kube_decode_object(a, o, (KubeKind)k, &items[n], NULL)) n++;
        }
        kube_cluster_replace(c, (KubeKind)k, items, n);
    }
}

static const KubeCard *card_named(const KubeTopology *t, KubeKind kind, const char *ns,
                                  const char *name) {
    for (u32 i = 0; i < t->card_count; i++) {
        const KubeObject *o = &t->cards[i].entry->o;
        if (o->kind == kind && str_eq(o->ns, str_from_cstr(ns)) &&
            str_eq(o->name, str_from_cstr(name)))
            return &t->cards[i];
    }
    return NULL;
}

static bool linked(const KubeTopology *t, const KubeCard *from, const KubeCard *to) {
    for (u32 i = 0; i < t->link_count; i++)
        if (&t->cards[t->links[i].from] == from && &t->cards[t->links[i].to] == to) return true;
    return false;
}

TEST(kube_topology_of_the_demo) {
    Arena *a = arena_new(KB(64));
    KubeCluster c = {0};
    load_demo(a, &c);
    KubeTopology t;
    kube_topology_build(a, &c, false, &t);
    // auth, default, monitoring, shop; kube-system hidden.
    CHECK_EQ(t.box_count, 4);
    CHECK_STR(t.boxes[0].ns, S("auth"));
    CHECK_STR(t.boxes[3].ns, S("shop"));
    CHECK(!card_named(&t, KUBE_DEPLOYMENT, "kube-system", "coredns"));
    const KubeCard *backend = card_named(&t, KUBE_DEPLOYMENT, "shop", "backend");
    const KubeCard *frontend = card_named(&t, KUBE_DEPLOYMENT, "shop", "frontend");
    const KubeCard *worker = card_named(&t, KUBE_DEPLOYMENT, "shop", "worker");
    const KubeCard *postgres = card_named(&t, KUBE_STATEFULSET, "shop", "postgres");
    const KubeCard *search = card_named(&t, KUBE_SERVICE, "shop", "search");
    const KubeCard *svc_backend = card_named(&t, KUBE_SERVICE, "shop", "backend");
    const KubeCard *svc_postgres = card_named(&t, KUBE_SERVICE, "shop", "postgres");
    const KubeCard *ingress = card_named(&t, KUBE_INGRESS, "shop", "shop");
    const KubeCard *cron = card_named(&t, KUBE_CRONJOB, "shop", "nightly-report");
    const KubeCard *lone = card_named(&t, KUBE_POD, "default", "debug-shell");
    CHECK(backend && frontend && worker && postgres && search && svc_backend && ingress && cron);
    CHECK(lone && lone->health == KUBE_HEALTH_OK);
    // Pods, ReplicaSets and Jobs that something owns are not cards.
    CHECK(!card_named(&t, KUBE_REPLICASET, "shop", "backend-7c9f8d"));
    CHECK(!card_named(&t, KUBE_JOB, "shop", "nightly-report-29000000"));
    CHECK(!card_named(&t, KUBE_POD, "shop", "postgres-0"));
    CHECK_EQ(backend->health, KUBE_HEALTH_FAILING);
    CHECK_STR(backend->reason, S("CrashLoopBackOff"));
    CHECK_EQ(backend->pods, 3);
    CHECK_EQ(backend->restarts, 7);
    CHECK_EQ(backend->ready, 2);
    CHECK_EQ(backend->desired, 3);
    CHECK_EQ(frontend->health, KUBE_HEALTH_OK);
    CHECK_EQ(worker->health, KUBE_HEALTH_IDLE);
    CHECK_EQ(cron->health, KUBE_HEALTH_IDLE);
    CHECK_EQ(cron->pods, 1); // the Job's pod, through the Job
    CHECK_EQ(search->health, KUBE_HEALTH_FAILING);
    CHECK_STR(search->reason, S("selects no pods"));
    CHECK(linked(&t, svc_backend, backend));
    CHECK(linked(&t, svc_postgres, postgres));
    CHECK(linked(&t, ingress, svc_backend));
    CHECK(!linked(&t, svc_backend, frontend));
    CHECK_EQ(ingress->health, KUBE_HEALTH_OK);
    // The system namespaces when asked.
    KubeTopology all;
    kube_topology_build(a, &c, true, &all);
    CHECK_EQ(all.box_count, 5);
    const KubeEntry **pods;
    u32 n = kube_card_pods(a, &c, backend->entry, &pods);
    CHECK_EQ(n, 3);
    CHECK(n && str_starts_with(pods[0]->o.name, S("backend-")));
    // A Service's pods are those its selector selects; one that selects none has none.
    CHECK_EQ(kube_card_pods(a, &c, svc_backend->entry, &pods), 3);
    CHECK_EQ(kube_card_pods(a, &c, search->entry, &pods), 0);
    kube_cluster_free(&c);
    arena_free(a);
}

TEST(kube_topology_ingress_to_a_missing_service) {
    Arena *a = arena_new(KB(16));
    KubeCluster c = {0};
    KubeRoute route = {.service = S("gone")};
    KubeObject in = {
        .kind = KUBE_INGRESS, .name = S("i"), .ns = S("n"), .routes = &route, .route_count = 1};
    kube_cluster_replace(&c, KUBE_INGRESS, &in, 1);
    KubeTopology t;
    kube_topology_build(a, &c, false, &t);
    CHECK_EQ(t.card_count, 1);
    CHECK_EQ(t.cards[0].health, KUBE_HEALTH_FAILING);
    CHECK_STR(t.cards[0].reason, S("names a missing service"));
    kube_cluster_free(&c);
    arena_free(a);
}

TEST(kube_topology_of_pods_with_no_card) {
    // Pods only in a system namespace, which is hidden: no card for them to join.
    Arena *a = arena_new(KB(16));
    KubeCluster c = {0};
    KubeObject pod = {.kind = KUBE_POD, .name = S("dns"), .ns = S("kube-system")};
    kube_cluster_replace(&c, KUBE_POD, &pod, 1);
    KubeTopology t;
    kube_topology_build(a, &c, false, &t);
    CHECK_EQ(t.card_count, 0);
    kube_cluster_free(&c);
    arena_free(a);
}

// --- the engine ---------------------------------------------------------------------------

// A scenario file: the demo's, or text of its own.
static void scenario(char *path, const char *text) {
    if (!text) {
        snprintf(path, 1024, "%s/tests/data/kube/demo.json", WYE_SOURCE_DIR);
    } else {
        snprintf(path, 1024, "/tmp/wye-kube-test-XXXXXX");
        CHECK(test_temp_file(path));
        CHECK(os_write_file(path, str_from_cstr(text)));
    }
    setenv("FAKE_KUBE_SCENARIO", path, 1);
}

// Polls until done says so, or 15 s.
static bool poll_until(KubeEngine *e, bool (*done)(KubeEngine *e)) {
    u64 end = os_now_ns() + 15000000000ull;
    while (os_now_ns() < end) {
        kube_engine_poll(e, os_now_ns());
        if (done(e)) return true;
        os_sleep_ms(5);
    }
    return false;
}

static bool synced(KubeEngine *e) {
    return kube_engine_synced(e);
}

static bool failed(KubeEngine *e) {
    return kube_engine_state(e) == KUBE_FAILED;
}

static bool worker_scaled(KubeEngine *e) {
    KubeEntry *w =
        kube_cluster_find(kube_engine_cluster(e), KUBE_DEPLOYMENT, S("shop"), S("worker"));
    return w && w->o.desired == 1;
}

TEST(kube_engine_lists_and_watches_the_demo) {
    char path[1024];
    scenario(path, NULL);
    KubeEngineOptions o = {.kubectl = WYE_FAKE_KUBE, .retry_min_ms = 50, .retry_max_ms = 200};
    KubeEngine *e = kube_engine_new(&o, NULL, NULL);
    CHECK(poll_until(e, synced));
    CHECK_EQ(kube_engine_state(e), KUBE_READY);
    CHECK(!strcmp(kube_engine_context(e), "kind-dev"));
    CHECK(!strcmp(kube_engine_server_version(e), "v1.31.2"));
    const KubeConfig *config = kube_engine_config(e);
    CHECK(config && config->count == 2);
    KubeCluster *c = kube_engine_cluster(e);
    CHECK_EQ(c->objects[KUBE_DEPLOYMENT].len, 6);
    CHECK_EQ(c->objects[KUBE_NODE].len, 0);
    CHECK(strstr(kube_engine_kind_error(e, KUBE_NODE), "no permission") != NULL);
    CHECK(!kube_engine_kind_error(e, KUBE_POD)[0]);
    // The scenario scales worker to one after 1.5 s, through the watch.
    CHECK(poll_until(e, worker_scaled));
    kube_engine_free(e);
}

// The 410 can arrive before the last kind finishes its first list. This scenario has
// no object events, so the extra generation can only be the new list of pods.
static bool pods_listed_again(KubeEngine *e) {
    return kube_engine_synced(e) && kube_engine_cluster(e)->generation > KUBE_KIND_COUNT;
}

TEST(kube_engine_lists_again_when_the_watch_is_too_old) {
    char path[1024];
    scenario(path, "{\"contexts\":[{\"name\":\"c\"}],\"current\":\"c\",\"gone_once\":[\"Pod\"],"
                   "\"objects\":[{\"kind\":\"Pod\",\"metadata\":{\"name\":\"p\",\"namespace\":"
                   "\"n\"}}]}");
    KubeEngineOptions o = {.kubectl = WYE_FAKE_KUBE, .retry_min_ms = 50, .retry_max_ms = 200};
    KubeEngine *e = kube_engine_new(&o, NULL, NULL);
    CHECK(poll_until(e, pods_listed_again));
    // /version, a list and a watch per kind, then another list and watch for pods.
    CHECK(kube_engine_requests(e) >= 1 + 2 * KUBE_KIND_COUNT + 2);
    CHECK_EQ(kube_engine_cluster(e)->objects[KUBE_POD].len, 1);
    CHECK_EQ(kube_engine_state(e), KUBE_READY);
    kube_engine_free(e);
    os_remove_file(path);
}

TEST(kube_engine_says_why_kubectl_failed) {
    char path[1024];
    scenario(path, "{\"contexts\":[{\"name\":\"c\"}],\"current\":\"c\",\"proxy_error\":"
                   "\"error: exec plugin: executable aws not found\"}");
    KubeEngineOptions o = {.kubectl = WYE_FAKE_KUBE, .retry_min_ms = 5000};
    KubeEngine *e = kube_engine_new(&o, NULL, NULL);
    CHECK(poll_until(e, failed));
    CHECK(strstr(kube_engine_error(e), "executable aws not found") != NULL);
    kube_engine_free(e);
    os_remove_file(path);
    // A context that is not there.
    scenario(path, "{\"contexts\":[{\"name\":\"c\"}],\"current\":\"c\"}");
    KubeEngineOptions o2 = {.kubectl = WYE_FAKE_KUBE, .context = "elsewhere", .retry_min_ms = 5000};
    e = kube_engine_new(&o2, NULL, NULL);
    CHECK(poll_until(e, failed));
    CHECK(strstr(kube_engine_error(e), "elsewhere") != NULL);
    kube_engine_free(e);
    os_remove_file(path);
    // No current context.
    scenario(path, "{\"contexts\":[{\"name\":\"c\"}]}");
    KubeEngineOptions o3 = {.kubectl = WYE_FAKE_KUBE, .retry_min_ms = 5000};
    e = kube_engine_new(&o3, NULL, NULL);
    CHECK(poll_until(e, failed));
    CHECK(strstr(kube_engine_error(e), "no current context") != NULL);
    kube_engine_free(e);
    os_remove_file(path);
    // No kubectl at all.
    KubeEngineOptions o4 = {.kubectl = "/nonexistent/wye-test/kubectl", .retry_min_ms = 5000};
    e = kube_engine_new(&o4, NULL, NULL);
    CHECK(poll_until(e, failed));
    CHECK(strstr(kube_engine_error(e), "could not be started") != NULL);
    kube_engine_free(e);
}
