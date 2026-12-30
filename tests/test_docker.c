// Containers: where Docker and Podman listen, the decoders of their replies, the machine, the
// topology of Compose projects and pods, the layout of the graph, and the engine and the podman
// program against tests/fake_docker.c run as a real process on a Unix socket.
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "docker/endpoint.h"
#include "docker/engine.h"
#include "docker/layout.h"
#include "docker/model.h"
#include "docker/podman.h"
#include "docker/topology.h"
#include "platform/os.h"
#include "platform/process.h"

#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- a throwaway folder --------------------------------------------------------------------------

typedef struct TempTree {
    char root[64];
    Array(char *) made; // removed in reverse order
} TempTree;

static void tree_new(TempTree *t) {
    memset(t, 0, sizeof *t);
    snprintf(t->root, sizeof t->root, "/tmp/wye_dk_XXXXXX");
    CHECK(test_temp_dir(t->root) != NULL);
}

static char *tree_path(TempTree *t, const char *rel) {
    usize n = strlen(t->root) + strlen(rel) + 2;
    char *p = malloc(n);
    snprintf(p, n, "%s/%s", t->root, rel);
    return p;
}

// Makes the folders of rel (and rel itself when dir), recorded for removal.
static void tree_dirs(TempTree *t, const char *rel, bool dir) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", rel);
    for (char *s = buf; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        char *p = tree_path(t, buf);
        if (mkdir(p, 0700) == 0)
            array_push(&t->made, p);
        else
            free(p);
        *s = '/';
    }
    if (dir) {
        char *p = tree_path(t, buf);
        if (mkdir(p, 0700) == 0)
            array_push(&t->made, p);
        else
            free(p);
    }
}

static void tree_file(TempTree *t, const char *rel, const char *text) {
    tree_dirs(t, rel, false);
    char *p = tree_path(t, rel);
    CHECK(os_write_file(p, str_from_cstr(text)));
    array_push(&t->made, p);
}

static void tree_free(TempTree *t) {
    for (usize i = t->made.len; i > 0; i--) {
        char *p = t->made.items[i - 1];
        if (unlink(p) != 0) rmdir(p);
        free(p);
    }
    array_free(&t->made);
    rmdir(t->root);
}

// --- endpoint --------------------------------------------------------------------------------

static DockerLookup lookup_in(const TempTree *t, const char *const *sockets) {
    return (DockerLookup){.home = t->root, .sockets = sockets};
}

TEST(docker_endpoint_host_path) {
    char path[64];
    const char *err = NULL;
    CHECK(docker_host_path(S("unix:///var/run/docker.sock"), path, sizeof path, &err));
    CHECK_STR(str_from_cstr(path), S("/var/run/docker.sock"));
    CHECK(!docker_host_path(S("tcp://127.0.0.1:2375"), path, sizeof path, &err));
    CHECK(strstr(err, "tcp://") != NULL);
    CHECK(!docker_host_path(S("ssh://me@host"), path, sizeof path, &err));
    CHECK(strstr(err, "ssh://") != NULL);
    CHECK(!docker_host_path(S("unix://relative"), path, sizeof path, &err));
    CHECK(!docker_host_path(S("npipe:////./pipe/docker"), path, sizeof path, &err));
    CHECK(!docker_host_path(
        S("unix:///a/very/long/path/that/does/not/fit/in/sixty/four/bytes/at/all/x"), path,
        sizeof path, &err));
    CHECK_STR(str_from_cstr(docker_rule_name(DOCKER_RULE_CONTEXT)), S("context"));
}

TEST(docker_endpoint_precedence) {
    TempTree t;
    tree_new(&t);
    tree_file(&t, ".docker/run/docker.sock", "");
    tree_file(&t, ".docker/config.json", "{\"currentContext\": \"colima\"}");
    // The folder of a context is the SHA-256 of its name.
    tree_file(&t,
              ".docker/contexts/meta/"
              "f24fd3749c1368328e2b149bec149cb6795619f244c5b584e844961215dadd16/meta.json",
              "{\"Name\":\"colima\",\"Endpoints\":{\"docker\":{\"Host\":"
              "\"unix:///tmp/colima/docker.sock\"}}}");
    const char *const sockets[] = {"~/.docker/run/docker.sock", NULL};
    DockerLookup l = lookup_in(&t, sockets);
    DockerEndpoint ep;

    l.setting = "unix:///from/settings.sock";
    l.docker_host = "unix:///from/env.sock";
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SETTINGS);
    CHECK_STR(str_from_cstr(ep.path), S("/from/settings.sock"));

    l.setting = "";
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_ENV);
    CHECK_STR(str_from_cstr(ep.path), S("/from/env.sock"));
    CHECK_STR(str_from_cstr(ep.why), S("DOCKER_HOST"));

    l.docker_host = NULL;
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_CONTEXT);
    CHECK_STR(str_from_cstr(ep.path), S("/tmp/colima/docker.sock"));
    CHECK(strstr(ep.why, "context colima") != NULL);
    CHECK(strstr(ep.why, "~/.docker/contexts/meta/f24fd374") != NULL);

    // The default context is DOCKER_HOST or the default socket: the next rule.
    l.docker_context = "default";
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SOCKET);
    CHECK(strstr(ep.path, ".docker/run/docker.sock") != NULL);
    CHECK_STR(str_from_cstr(ep.why), S("socket ~/.docker/run/docker.sock"));
    tree_free(&t);
}

TEST(docker_endpoint_context_variants) {
    TempTree t;
    tree_new(&t);
    // DOCKER_CONFIG holds config.json and the contexts.
    tree_file(&t, "cfg/config.json", "{\"currentContext\": \"desktop-linux\"}");
    tree_file(&t,
              "cfg/contexts/meta/"
              "fe9c6bd7a66301f49ca9b6a70b217107cd1284598bfc254700c989b916da791e/meta.json",
              "{\"Endpoints\":{\"docker\":{\"Host\":\"unix:///home/me/.docker/desktop/"
              "docker.sock\"}}}");
    tree_file(&t,
              "cfg/contexts/meta/"
              "f24fd3749c1368328e2b149bec149cb6795619f244c5b584e844961215dadd16/meta.json",
              "{\"Endpoints\":{\"docker\":{\"Host\":\"ssh://me@far\"}}}");
    char *cfg = tree_path(&t, "cfg");
    const char *const none[] = {NULL};
    DockerLookup l = lookup_in(&t, none);
    l.docker_config = cfg;
    DockerEndpoint ep;
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_CONTEXT);
    CHECK_STR(str_from_cstr(ep.path), S("/home/me/.docker/desktop/docker.sock"));
    // DOCKER_CONTEXT wins over currentContext, and an ssh:// host is refused.
    l.docker_context = "colima";
    CHECK(!docker_endpoint_find(&l, &ep));
    CHECK(!ep.ok);
    CHECK_EQ(ep.rule, DOCKER_RULE_CONTEXT);
    CHECK(strstr(ep.error, "ssh://") != NULL);
    // A context whose folder is missing: said, and the sockets are tried.
    l.docker_context = "nowhere";
    CHECK(!docker_endpoint_find(&l, &ep));
    CHECK(strstr(ep.error, "context nowhere") != NULL);
    free(cfg);
    tree_free(&t);
}

TEST(docker_endpoint_refused_and_missing) {
    TempTree t;
    tree_new(&t);
    tree_file(&t, "sock", "");
    tree_dirs(&t, "run/docker.sock", true); // a folder is not a socket
    tree_file(&t, "xdg/docker.sock", "");
    const char *const sockets[] = {"~/missing.sock", "~/run/docker.sock",
                                   "$XDG_RUNTIME_DIR/docker.sock", "~/sock", NULL};
    DockerLookup l = lookup_in(&t, sockets);
    DockerEndpoint ep;
    // No config.json at all, no XDG_RUNTIME_DIR: the last socket.
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SOCKET);
    CHECK(str_ends_with(str_from_cstr(ep.path), S("/sock")));
    char *xdg = tree_path(&t, "xdg");
    l.xdg_runtime_dir = xdg;
    CHECK(docker_endpoint_find(&l, &ep));
    CHECK(str_ends_with(str_from_cstr(ep.path), S("xdg/docker.sock")));
    // A tcp:// DOCKER_HOST is refused, not skipped for a socket.
    l.docker_host = "tcp://10.0.0.2:2376";
    CHECK(!docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_ENV);
    CHECK(strstr(ep.error, "DOCKER_HOST") && strstr(ep.error, "tcp://"));
    l.docker_host = NULL;
    l.setting = "ssh://me@host";
    CHECK(!docker_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SETTINGS);
    CHECK(strstr(ep.error, "ssh://") != NULL);
    // Nothing anywhere.
    const char *const none[] = {"~/missing.sock", NULL};
    DockerLookup empty = lookup_in(&t, none);
    CHECK(!docker_endpoint_find(&empty, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_NONE);
    CHECK(strstr(ep.error, "not found") != NULL);
    // Without a home folder, "~/" sockets are skipped rather than taken from "/".
    DockerLookup homeless = {.sockets = none};
    CHECK(!docker_endpoint_find(&homeless, &ep));
    free(xdg);
    tree_free(&t);
}

TEST(docker_endpoint_from_env) {
    DockerLookup l;
    docker_lookup_from_env(&l, "unix:///x.sock");
    CHECK_STR(str_from_cstr(l.setting), S("unix:///x.sock"));
    CHECK(l.sockets == NULL);
    const char *home = getenv("HOME");
    CHECK((home == NULL) == (l.home == NULL));
}

// --- model ---------------------------------------------------------------------------------

TEST(docker_clean_and_states) {
    Arena *a = arena_new(KB(4));
    CHECK_STR(docker_clean(a,
                           S("we\x01"
                             "b\x1b[31m\tx"),
                           0),
              S("web[31m x"));
    CHECK_STR(docker_clean(a,
                           S("a\xc2\x85"
                             "b\x7f"),
                           0),
              S("ab"));
    // Cut on a character boundary: "é" is two bytes and does not fit in 4.
    CHECK_STR(docker_clean(a, S("abc\xc3\xa9"), 4), S("abc"));
    CHECK_EQ(docker_state_parse(S("running")), DOCKER_RUNNING);
    CHECK_EQ(docker_state_parse(S("restarting")), DOCKER_RESTARTING);
    CHECK_EQ(docker_state_parse(S("weird")), DOCKER_EXITED);
    CHECK_STR(str_from_cstr(docker_state_name(DOCKER_PAUSED)), S("paused"));
    CHECK(docker_state_stopped(DOCKER_DEAD));
    CHECK(!docker_state_stopped(DOCKER_RUNNING));
    arena_free(a);
}

TEST(docker_cpu_and_memory) {
    DockerStats prev = {
        .cpu_total = 1000000000ull, .system = 1000000000000ull, .online_cpus = 4, .valid = true};
    DockerStats cur = prev;
    cur.cpu_total += 500000000ull; // half a second of processor time
    cur.system += 4000000000ull;   // in one second of four processors
    // 0.5 / 4 * 4 * 100
    CHECK(fabs(docker_cpu_percent(&prev, &cur) - 50.0) < 1e-9);
    cur.online_cpus = 8;
    CHECK(fabs(docker_cpu_percent(&prev, &cur) - 100.0) < 1e-9);
    CHECK(docker_cpu_percent(NULL, &cur) < 0);
    CHECK(docker_cpu_percent(&cur, &prev) < 0); // backwards
    DockerStats same = prev;
    CHECK(docker_cpu_percent(&prev, &same) < 0); // no time passed
    DockerStats m = {.memory_usage = 100u << 20, .memory_inactive = 30u << 20};
    CHECK_EQ(docker_memory_bytes(&m), 70u << 20);
    m.memory_inactive = 200u << 20;
    CHECK_EQ(docker_memory_bytes(&m), 0);
}

TEST(docker_decoders_refuse_malformed) {
    Arena *a = arena_new(KB(16));
    DockerContainer *list;
    u32 n;
    Str err = {0};
    CHECK(!docker_decode_list(a, S("{\"Id\": \"x\"}"), &list, &n, &err));
    CHECK(err.len > 0);
    CHECK(!docker_decode_list(a, S("[{\"Id\": 7}]"), &list, &n, &err));
    CHECK(strstr(str_cstr(a, err), "Id") != NULL);
    CHECK(!docker_decode_list(a, S("[{\"Id\": \"abc\", \"Names\": [\"/x\"]"), &list, &n, &err));
    CHECK(!docker_decode_list(a, S("[3]"), &list, &n, &err));
    CHECK(docker_decode_list(a, S("[]"), &list, &n, &err));
    CHECK_EQ(n, 0);
    // Wrong types for optional fields take their defaults.
    CHECK(docker_decode_list(a,
                             S("[{\"Id\":\"abc\",\"Names\":5,\"Labels\":[1],\"Ports\":{},"
                               "\"State\":{\"Running\":true},\"Mounts\":[7],"
                               "\"NetworkSettings\":{\"Networks\":[]}}]"),
                             &list, &n, &err));
    CHECK_EQ(n, 1);
    CHECK_STR(list[0].name, S("abc"));
    CHECK_EQ(list[0].label_count, 0);
    CHECK_EQ(list[0].mount_count, 0);
    CHECK_EQ(list[0].state, DOCKER_EXITED);
    DockerInspect in;
    CHECK(!docker_decode_inspect(a, S("[]"), &in, &err));
    CHECK(!docker_decode_inspect(a, S("{\"Config\": {}}"), &in, &err));
    CHECK(!docker_decode_inspect(a, S("{\"Id\": \"abc\", \"Config\": {\"Env\": [\"A=1\""), &in,
                                 &err));
    DockerStats st;
    CHECK(!docker_decode_stats(a, S("[]"), &st, &err));
    CHECK(!docker_decode_stats(a, S("{\"cpu_stats\": "), &st, &err));
    // A stopped container's stats: decoded, but not valid.
    CHECK(docker_decode_stats(a, S("{\"cpu_stats\": {}, \"memory_stats\": {}}"), &st, &err));
    CHECK(!st.valid);
    DockerEvent ev;
    CHECK(!docker_decode_event(a, S("{\"Type\":\"container\"}"), &ev, &err));
    CHECK(!docker_decode_event(a, S("{\"Action\":\"start\"}"), &ev, &err));
    CHECK(!docker_decode_event(a, S("not json"), &ev, &err));
    DockerVersion v;
    CHECK(!docker_decode_version(a, S("{\"Version\":\"27.0\"}"), &v, &err));
    CHECK(!docker_decode_version(a, S("{\"ApiVersion\":\"one.two\"}"), &v, &err));
    CHECK(!docker_decode_version(a, S("{\"ApiVersion\":\"1.\"}"), &v, &err));
    CHECK(docker_decode_version(a, S("{\"ApiVersion\":\"1.40\",\"Version\":\"19.03\"}"), &v, &err));
    CHECK(!docker_api_supported(&v));
    CHECK(docker_decode_version(a, S("{\"ApiVersion\":\"1.41\"}"), &v, &err));
    CHECK(docker_api_supported(&v));
    CHECK(docker_decode_version(a, S("{\"ApiVersion\":\"2.0\"}"), &v, &err));
    CHECK(docker_api_supported(&v));
    CHECK_STR(docker_error_message(a, S("{\"message\": \"No such container: x\"}")),
              S("No such container: x"));
    CHECK_STR(docker_error_message(a, S("  page not found\n")), S("page not found"));
    arena_free(a);
}

TEST(docker_decoders_bounds) {
    Arena *a = arena_new(MB(1));
    ByteBuf b = {0};
    Str s;
    // More containers than the bound: the first ones are kept.
    array_push(&b, '[');
    for (u32 i = 0; i < DOCKER_MAX_CONTAINERS + 10; i++) {
        s = str_fmt(a, "%s{\"Id\":\"id%u\",\"Names\":[\"/c%u\"]}", i ? "," : "", i, i);
        array_append(&b, (const u8 *)s.ptr, s.len);
    }
    array_push(&b, ']');
    DockerContainer *list;
    u32 n;
    CHECK(docker_decode_list(a, (Str){(const char *)b.items, b.len}, &list, &n, NULL));
    CHECK_EQ(n, DOCKER_MAX_CONTAINERS);
    CHECK_STR(list[n - 1].name, str_fmt(a, "c%u", DOCKER_MAX_CONTAINERS - 1));
    // Labels, names, ports, networks and aliases.
    array_clear(&b);
    s = S("[{\"Id\":\"x\",\"Names\":[\"/");
    array_append(&b, (const u8 *)s.ptr, s.len);
    for (u32 i = 0; i < 1000; i++) array_push(&b, 'n');
    s = S("\"],\"Labels\":{");
    array_append(&b, (const u8 *)s.ptr, s.len);
    for (u32 i = 0; i < 300; i++) {
        s = str_fmt(a, "%s\"k%u\":\"v\\u0007%u\"", i ? "," : "", i, i);
        array_append(&b, (const u8 *)s.ptr, s.len);
    }
    s = S("},\"Ports\":[");
    array_append(&b, (const u8 *)s.ptr, s.len);
    for (u32 i = 0; i < 100; i++) {
        s = str_fmt(a, "%s{\"PrivatePort\":%u,\"PublicPort\":70000}", i ? "," : "", i);
        array_append(&b, (const u8 *)s.ptr, s.len);
    }
    s = S("],\"NetworkSettings\":{\"Networks\":{");
    array_append(&b, (const u8 *)s.ptr, s.len);
    for (u32 i = 0; i < 40; i++) {
        s = str_fmt(a,
                    "%s\"net%u\":{\"Aliases\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\","
                    "\"i\",\"j\",\"k\",\"l\",\"m\",\"n\",\"o\",\"p\",\"q\",\"r\"]}",
                    i ? "," : "", i);
        array_append(&b, (const u8 *)s.ptr, s.len);
    }
    s = S("}}}]");
    array_append(&b, (const u8 *)s.ptr, s.len);
    CHECK(docker_decode_list(a, (Str){(const char *)b.items, b.len}, &list, &n, NULL));
    CHECK_EQ(n, 1);
    CHECK_EQ(list[0].name.len, DOCKER_MAX_TEXT);
    CHECK_EQ(list[0].label_count, DOCKER_MAX_LABELS);
    CHECK_STR(list[0].labels[5].value, S("v5")); // the control character removed
    CHECK_EQ(list[0].port_count, DOCKER_MAX_PORTS);
    CHECK_EQ(list[0].ports[3].public_port, 0); // out of range: not published
    CHECK_EQ(list[0].network_count, DOCKER_MAX_NETWORKS);
    CHECK_EQ(list[0].networks[0].alias_count, DOCKER_MAX_ALIASES);
    // The environment.
    array_clear(&b);
    s = S("{\"Id\":\"x\",\"Config\":{\"Env\":[\"BIG=");
    array_append(&b, (const u8 *)s.ptr, s.len);
    for (u32 i = 0; i < 10000; i++) array_push(&b, 'v');
    array_push(&b, '"');
    for (u32 i = 0; i < 1100; i++) {
        s = str_fmt(a, ",\"E%u=%u\"", i, i);
        array_append(&b, (const u8 *)s.ptr, s.len);
    }
    s = S(",\"=nameless\",\"NOVALUE\"]}}");
    array_append(&b, (const u8 *)s.ptr, s.len);
    DockerInspect in;
    CHECK(docker_decode_inspect(a, (Str){(const char *)b.items, b.len}, &in, NULL));
    CHECK_EQ(in.env_count, DOCKER_MAX_ENV);
    CHECK_STR(in.env[0].name, S("BIG"));
    CHECK_EQ(in.env[0].value.len, DOCKER_MAX_VALUE);
    array_free(&b);
    arena_free(a);
}

static DockerContainer mk_container(Arena *a, const char *name, DockerState state,
                                    const char *status) {
    DockerContainer c = {0};
    c.name = str_from_cstr(name);
    c.id = str_fmt(a, "%s-id", name);
    c.image = S("postgres:16");
    c.state = state;
    c.status = str_from_cstr(status);
    return c;
}

TEST(docker_machine_merge_and_generation) {
    Arena *a = arena_new(KB(16));
    DockerMachine m = {0};
    DockerContainer list[3] = {mk_container(a, "web", DOCKER_RUNNING, "Up 1 minute"),
                               mk_container(a, "db", DOCKER_RUNNING, "Up 1 minute"),
                               mk_container(a, "cache", DOCKER_EXITED, "Exited (0)")};
    docker_machine_merge(&m, list, 3, 1000);
    CHECK_EQ(m.entries.len, 3);
    CHECK_STR(m.entries.items[0]->c.name, S("cache")); // sorted by name
    CHECK(m.entries.items[0]->inspect_wanted);
    u64 g = m.generation;
    CHECK(g > 0);
    // The same list in another order: nothing changed.
    DockerContainer again[3] = {list[2], list[0], list[1]};
    docker_machine_merge(&m, again, 3, 2000);
    CHECK_EQ(m.generation, g);
    // An inspect: kept across merges, the same one twice bumps once.
    DockerEnv env[1] = {{S("PGDATA"), S("/data")}};
    DockerInspect in = {.id = list[1].id, .env = env, .env_count = 1};
    docker_machine_set_inspect(&m, &in);
    CHECK_EQ(m.generation, g + 1);
    docker_machine_set_inspect(&m, &in);
    CHECK_EQ(m.generation, g + 1);
    DockerEntry *db = docker_machine_find(&m, list[1].id);
    CHECK(db && db->inspect && !db->inspect_wanted);
    list[1].status = S("Up 2 minutes");
    docker_machine_merge(&m, list, 3, 3000);
    CHECK_EQ(m.generation, g + 2);
    db = docker_machine_find(&m, list[1].id);
    CHECK(db && db->inspect && str_eq(db->inspect->env[0].value, S("/data")));
    CHECK_STR(db->c.status, S("Up 2 minutes"));
    // Gone.
    docker_machine_merge(&m, list, 2, 4000);
    CHECK_EQ(m.entries.len, 2);
    CHECK_EQ(m.generation, g + 3);
    CHECK(docker_machine_find(&m, list[2].id) == NULL);
    // An inspect for a container that is gone is dropped.
    DockerInspect gone = {.id = list[2].id};
    docker_machine_set_inspect(&m, &gone);
    CHECK_EQ(m.generation, g + 3);
    u32 running, total;
    docker_machine_counts(&m, &running, &total);
    CHECK_EQ(running, 2);
    CHECK_EQ(total, 2);
    docker_machine_free(&m);
    arena_free(a);
}

TEST(docker_machine_stats_ring) {
    Arena *a = arena_new(KB(4));
    DockerMachine m = {0};
    DockerContainer c = mk_container(a, "web", DOCKER_RUNNING, "Up");
    docker_machine_merge(&m, &c, 1, 0);
    DockerStats s = {.cpu_total = 1000000000ull,
                     .system = 1000000000000ull,
                     .online_cpus = 2,
                     .memory_usage = 50u << 20,
                     .memory_inactive = 10u << 20,
                     .memory_limit = 1u << 30,
                     .valid = true};
    u64 sec = 1000000000ull;
    docker_machine_add_stats(&m, c.id, &s, 10 * sec);
    DockerEntry *e = m.entries.items[0];
    CHECK(e->cpu < 0); // no CPU before the second sample
    CHECK_EQ(e->memory, 40u << 20);
    s.cpu_total += 200000000ull;
    s.system += 2000000000ull;
    docker_machine_add_stats(&m, c.id, &s, 11 * sec);
    CHECK(fabs(e->cpu - 20.0) < 1e-6);
    CHECK_EQ(m.stats_generation, 2);
    CHECK_EQ(e->ring_count, 2);
    CHECK(fabs(e->memory_ring[1] - 40.0f) < 1e-3);
    double cpu;
    u64 mem;
    docker_machine_totals(&m, &cpu, &mem);
    CHECK(fabs(cpu - 20.0) < 1e-6);
    CHECK_EQ(mem, 40u << 20);
    // Eleven minutes later the old samples are out of the window.
    s.cpu_total += 1;
    s.system += 1;
    docker_machine_add_stats(&m, c.id, &s, 11 * sec + 660 * sec);
    CHECK_EQ(e->ring_count, 1);
    // A ring full of samples a second apart holds at most its size.
    for (u32 i = 0; i < DOCKER_STATS_RING + 50; i++) {
        s.cpu_total += 1000;
        s.system += 1000000;
        docker_machine_add_stats(&m, c.id, &s, 700 * sec + i * sec);
    }
    CHECK(e->ring_count <= DOCKER_STATS_RING);
    // A reply without counters (a stopped container).
    DockerStats empty = {0};
    docker_machine_add_stats(&m, c.id, &empty, 2000 * sec);
    CHECK(e->cpu < 0);
    docker_machine_free(&m);
    arena_free(a);
}

// An entry whose ring holds readings at the given milliseconds, the value of each its index + 1.
static DockerEntry *entry_with_readings(const u64 *ms, u32 n) {
    DockerEntry *e = calloc(1, sizeof *e);
    for (u32 i = 0; i < n; i++) {
        e->sample_ns[i] = ms[i] * 1000000ull;
        e->cpu_ring[i] = (f32)(i + 1);
        e->memory_ring[i] = (f32)(i + 1) * 10;
    }
    e->ring_head = n % DOCKER_STATS_RING;
    e->ring_count = n;
    return e;
}

TEST(docker_stats_columns_place_readings_by_time) {
    u64 sec = 1000000000ull;
    // A reading a second for four seconds: the last four columns of ten.
    u64 steady[] = {1000, 2000, 3000, 4000};
    DockerEntry *e = entry_with_readings(steady, 4);
    f32 cpu[10], mem[10];
    docker_stats_columns(e, 4 * sec, sec, 10, cpu, mem);
    for (u32 i = 0; i < 6; i++) CHECK(cpu[i] < 0);
    CHECK(fabsf(cpu[6] - 1) < 1e-6f && fabsf(cpu[9] - 4) < 1e-6f);
    CHECK(fabsf(mem[9] - 40) < 1e-6f);
    free(e);
}

TEST(docker_stats_columns_leave_a_pause_as_a_gap) {
    u64 sec = 1000000000ull;
    // Two seconds of readings, a pause of five, two more: the pause stays empty.
    u64 paused[] = {1000, 2000, 8000, 9000};
    DockerEntry *e = entry_with_readings(paused, 4);
    f32 cpu[10], mem[10];
    docker_stats_columns(e, 9 * sec, sec, 10, cpu, mem);
    CHECK(fabsf(cpu[1] - 1) < 1e-6f && fabsf(cpu[2] - 2) < 1e-6f);
    for (u32 i = 3; i < 8; i++) CHECK(cpu[i] < 0);
    CHECK(fabsf(cpu[8] - 3) < 1e-6f && fabsf(cpu[9] - 4) < 1e-6f);
    free(e);
}

TEST(docker_stats_columns_cover_a_reading_a_little_late) {
    u64 sec = 1000000000ull;
    // Columns end at 1, 2 ... 6 s. 1.9 s to 3.2 s skips a column; the later reading fills it.
    // 3.2 s to 5.9 s is too far.
    u64 late[] = {1900, 3200, 5900};
    DockerEntry *e = entry_with_readings(late, 3);
    f32 cpu[6], mem[6];
    docker_stats_columns(e, 6 * sec, sec, 6, cpu, mem);
    CHECK(fabsf(cpu[1] - 1) < 1e-6f);
    CHECK(fabsf(cpu[2] - 2) < 1e-6f && fabsf(cpu[3] - 2) < 1e-6f);
    CHECK(cpu[4] < 0);
    CHECK(fabsf(cpu[5] - 3) < 1e-6f);
    // Two readings in one column: the later one.
    u64 twice[] = {4100, 4900};
    DockerEntry *f = entry_with_readings(twice, 2);
    docker_stats_columns(f, 5 * sec, sec, 6, cpu, mem);
    CHECK(fabsf(cpu[5] - 2) < 1e-6f);
    CHECK(cpu[4] < 0);
    free(e);
    free(f);
}

TEST(docker_stats_columns_bridge_one_and_a_half_columns_at_most) {
    u64 sec = 1000000000ull;
    // 1.5 s apart exactly: the column between is the later reading's.
    u64 edge[] = {1000, 2500};
    DockerEntry *e = entry_with_readings(edge, 2);
    f32 cpu[3], mem[3];
    docker_stats_columns(e, 3 * sec, sec, 3, cpu, mem);
    CHECK(fabsf(cpu[0] - 1) < 1e-6f);
    CHECK(fabsf(cpu[1] - 2) < 1e-6f && fabsf(cpu[2] - 2) < 1e-6f);
    // No width for a column: every column is a gap.
    docker_stats_columns(e, 3 * sec, 0, 3, cpu, mem);
    for (u32 i = 0; i < 3; i++) CHECK(cpu[i] < 0 && mem[i] < 0);
    free(e);
}

TEST(docker_stats_columns_start_at_the_window) {
    u64 sec = 1000000000ull;
    // The first reading is older than the window: its successor still covers from column 0.
    u64 old[] = {1000, 2200};
    DockerEntry *e = entry_with_readings(old, 2);
    f32 cpu[2], mem[2];
    docker_stats_columns(e, 3500ull * 1000000ull, sec, 2, cpu, mem);
    CHECK(fabsf(cpu[0] - 2) < 1e-6f && cpu[1] < 0);
    // A reading after the chart's now is left out.
    docker_stats_columns(e, 1500ull * 1000000ull, sec, 2, cpu, mem);
    CHECK(fabsf(cpu[1] - 1) < 1e-6f && cpu[0] < 0);
    free(e);
}

TEST(docker_machine_events) {
    Arena *a = arena_new(KB(4));
    DockerMachine m = {0};
    DockerContainer c = mk_container(a, "web", DOCKER_RUNNING, "Up");
    docker_machine_merge(&m, &c, 1, 0);
    DockerEntry *e = m.entries.items[0];
    e->inspect_wanted = false;
    DockerEvent ev = {.kind = DOCKER_EV_DIE, .action = S("die"), .id = c.id, .time = 100};
    u64 g = m.generation;
    CHECK(docker_machine_event(&m, &ev, 5));
    CHECK_EQ(e->flash, DOCKER_FLASH_STOP);
    CHECK_EQ(e->flash_ns, 5);
    CHECK_EQ(e->c.state, DOCKER_EXITED);
    CHECK(m.generation > g);
    CHECK(e->inspect_wanted);
    ev = (DockerEvent){.kind = DOCKER_EV_START, .action = S("start"), .id = c.id, .time = 101};
    CHECK(docker_machine_event(&m, &ev, 6));
    CHECK_EQ(e->flash, DOCKER_FLASH_START);
    CHECK_EQ(e->c.state, DOCKER_RUNNING);
    ev = (DockerEvent){.kind = DOCKER_EV_RESTART, .action = S("restart"), .id = c.id, .time = 102};
    CHECK(docker_machine_event(&m, &ev, 7));
    CHECK_EQ(e->flash, DOCKER_FLASH_RESTART);
    CHECK_EQ(e->restarting_since_ns, 7);
    e->inspect_wanted = false;
    ev = (DockerEvent){
        .kind = DOCKER_EV_HEALTH, .action = S("health_status: healthy"), .id = c.id, .time = 103};
    CHECK(!docker_machine_event(&m, &ev, 8));
    CHECK_EQ(e->flash, DOCKER_FLASH_RESTART); // no flash for health
    CHECK_STR(str_from_cstr(e->events[e->event_count - 1].action), S("health_status: healthy"));
    ev = (DockerEvent){.kind = DOCKER_EV_KILL, .action = S("kill"), .id = c.id};
    CHECK(!docker_machine_event(&m, &ev, 9));
    CHECK_EQ(e->flash, DOCKER_FLASH_STOP);
    // The log keeps the last few.
    for (u32 i = 0; i < 20; i++) {
        ev = (DockerEvent){.kind = DOCKER_EV_HEALTH,
                           .action = S("health_status: healthy"),
                           .id = c.id,
                           .time = 200 + i};
        docker_machine_event(&m, &ev, 10);
    }
    CHECK_EQ(e->event_count, DOCKER_EVENT_LOG);
    CHECK_EQ(e->events[DOCKER_EVENT_LOG - 1].time, 219);
    // A container not known yet: the list is wanted.
    ev = (DockerEvent){.kind = DOCKER_EV_CREATE, .action = S("create"), .id = S("new")};
    CHECK(docker_machine_event(&m, &ev, 11));
    ev = (DockerEvent){.kind = DOCKER_EV_OTHER, .action = S("exec_start: sh"), .id = c.id};
    CHECK(!docker_machine_event(&m, &ev, 12));
    docker_machine_free(&m);
    arena_free(a);
}

TEST(docker_machine_generate) {
    DockerMachine m = {0};
    docker_machine_generate(&m, 20, 10, 5000000000ull);
    CHECK_EQ(m.entries.len, 200);
    u32 running, total;
    docker_machine_counts(&m, &running, &total);
    CHECK(running > 150 && running < 200);
    double cpu;
    u64 mem;
    docker_machine_totals(&m, &cpu, &mem);
    CHECK(cpu > 1.0);
    CHECK(mem > (u64)running * (10u << 20));
    u32 inspected = 0;
    for (usize i = 0; i < m.entries.len; i++) inspected += m.entries.items[i]->inspect != NULL;
    CHECK_EQ(inspected, 200);
    // Deterministic.
    DockerMachine m2 = {0};
    docker_machine_generate(&m2, 20, 10, 5000000000ull);
    for (usize i = 0; i < m.entries.len; i++) {
        CHECK_STR(m.entries.items[i]->c.id, m2.entries.items[i]->c.id);
        CHECK(m.entries.items[i]->cpu == m2.entries.items[i]->cpu);
    }
    docker_machine_free(&m);
    docker_machine_free(&m2);
}

// --- topology --------------------------------------------------------------------------------

// A container described in one line: networks "a,b"; env and labels "K=V|K2=V2"; aliases
// "net=alias,alias". project NULL: standalone.
typedef struct TSpec {
    const char *name, *project, *service, *image, *nets, *env, *labels, *config, *aliases;
} TSpec;

typedef struct TScene {
    DockerContainer *c;
    DockerInspect *in;
    DockerNode *nodes;
    u32 count;
    DockerTopology t;
} TScene;

// Splits "x<sep>y" in place into Strs.
static u32 t_split(Arena *a, const char *text, char sep, Str **out) {
    *out = NULL;
    if (!text || !*text) return 0;
    u32 n = 1;
    for (const char *p = text; *p; p++) n += *p == sep;
    *out = arena_alloc_n(a, Str, n);
    Str s = str_from_cstr(text);
    for (u32 i = 0; i < n; i++) {
        usize at = str_find_char(s, sep);
        (*out)[i] = at == STR_NPOS ? s : str_sub(s, 0, at);
        s = at == STR_NPOS ? (Str){0} : str_sub(s, at + 1, s.len);
    }
    return n;
}

static void t_scene(Arena *a, const TSpec *specs, u32 n, TScene *sc) {
    sc->count = n;
    sc->c = arena_alloc_n(a, DockerContainer, n);
    sc->in = arena_alloc_n(a, DockerInspect, n);
    sc->nodes = arena_alloc_n(a, DockerNode, n);
    for (u32 i = 0; i < n; i++) {
        const TSpec *s = &specs[i];
        DockerContainer *c = &sc->c[i];
        c->name = str_from_cstr(s->name);
        c->id = str_fmt(a, "%040u%s", i, "abcdefabcdefabcdefabcdef");
        c->image = str_from_cstr(s->image ? s->image : "busybox");
        c->state = DOCKER_RUNNING;
        Str *items;
        u32 k = t_split(a, s->labels, '|', &items);
        c->labels = arena_alloc_n(a, DockerLabel, k + 4);
        for (u32 j = 0; j < k; j++) {
            usize eq = str_find_char(items[j], '=');
            c->labels[c->label_count++] =
                (DockerLabel){str_sub(items[j], 0, eq), str_sub(items[j], eq + 1, items[j].len)};
        }
        if (s->project) {
            c->labels[c->label_count++] =
                (DockerLabel){S("com.docker.compose.project"), str_from_cstr(s->project)};
            c->labels[c->label_count++] = (DockerLabel){
                S("com.docker.compose.service"), str_from_cstr(s->service ? s->service : s->name)};
            if (s->config)
                c->labels[c->label_count++] = (DockerLabel){
                    S("com.docker.compose.project.config_files"), str_from_cstr(s->config)};
        }
        c->network_count = t_split(a, s->nets, ',', &items);
        c->networks = arena_alloc_n(a, DockerNetwork, c->network_count);
        for (u32 j = 0; j < c->network_count; j++) c->networks[j].name = items[j];
        if (s->aliases) {
            Str al = str_from_cstr(s->aliases);
            usize eq = str_find_char(al, '=');
            Str net = str_sub(al, 0, eq);
            Str *names;
            u32 an = t_split(a, str_cstr(a, str_sub(al, eq + 1, al.len)), ',', &names);
            for (u32 j = 0; j < c->network_count; j++)
                if (str_eq(c->networks[j].name, net))
                    for (u32 q = 0; q < an && q < DOCKER_MAX_ALIASES; q++)
                        c->networks[j].aliases[c->networks[j].alias_count++] = names[q];
        }
        DockerInspect *in = &sc->in[i];
        in->id = c->id;
        k = t_split(a, s->env, '|', &items);
        in->env = arena_alloc_n(a, DockerEnv, k);
        for (u32 j = 0; j < k; j++) {
            usize eq = str_find_char(items[j], '=');
            in->env[in->env_count++] =
                (DockerEnv){str_sub(items[j], 0, eq), str_sub(items[j], eq + 1, items[j].len)};
        }
        sc->nodes[i] = (DockerNode){c, in, S("")};
    }
    docker_topology_build(a, sc->nodes, n, &sc->t);
}

static i32 t_find(const TScene *sc, const char *name) {
    for (u32 i = 0; i < sc->count; i++)
        if (str_eq(sc->c[i].name, str_from_cstr(name))) return (i32)i;
    return -1;
}

static const DockerLink *t_link(const TScene *sc, const char *from, const char *to) {
    i32 f = t_find(sc, from), t = t_find(sc, to);
    for (u32 i = 0; i < sc->t.link_count; i++)
        if ((i32)sc->t.links[i].from == f && (i32)sc->t.links[i].to == t) return &sc->t.links[i];
    return NULL;
}

TEST(docker_topology_words) {
    Arena *a = arena_new(KB(4));
    CHECK_STR(docker_compose_env(a, S("docker-compose.prod.yml")), S("PROD"));
    CHECK_STR(docker_compose_env(a, S("/srv/x/compose.staging.yaml")), S("STAGING"));
    CHECK_STR(docker_compose_env(a, S("compose.yml")), S(""));
    CHECK_STR(docker_compose_env(a, S("docker-compose.yaml")), S(""));
    CHECK_STR(docker_compose_env(a, S("")), S(""));
    CHECK(docker_names_host(S("postgres"), S("postgres")));
    CHECK(docker_names_host(S("postgres:5432"), S("postgres")));
    CHECK(docker_names_host(S("postgres://u:p@postgres:5432/app"), S("postgres")));
    CHECK(docker_names_host(S("u@postgres/db"), S("postgres")));
    CHECK(docker_names_host(S("redis://redis"), S("redis")));
    CHECK(docker_names_host(S("host=db port=5432"), S("db")));
    CHECK(!docker_names_host(S("postgres_backup"), S("postgres")));
    CHECK(!docker_names_host(S("postgres.example.com"), S("postgres")));
    CHECK(!docker_names_host(S("mypostgres:5432"), S("postgres")));
    CHECK(!docker_names_host(S("postgres-2"), S("postgres")));
    CHECK(!docker_names_host(S("anything"), S("")));
    CHECK_STR(docker_image_base(S("docker.io/library/postgres@sha256:abcd")), S("postgres"));
    CHECK_STR(docker_image_base(S("registry:5000/team/redis:7-alpine")), S("redis"));
    CHECK_STR(docker_image_base(S("rabbitmq:3-management")), S("rabbitmq"));
    struct {
        const char *image;
        DockerKind kind;
    } kinds[] = {
        {"postgres:16", DOCKER_KIND_DATABASE},
        {"docker.io/library/postgres@sha256:00", DOCKER_KIND_DATABASE},
        {"mysql:8", DOCKER_KIND_DATABASE},
        {"mongo:7", DOCKER_KIND_DATABASE},
        {"clickhouse/clickhouse-server:24", DOCKER_KIND_DATABASE},
        {"elasticsearch:8.15.0", DOCKER_KIND_DATABASE},
        {"redis:7", DOCKER_KIND_CACHE},
        {"valkey/valkey:8", DOCKER_KIND_CACHE},
        {"memcached:1.6", DOCKER_KIND_CACHE},
        {"rabbitmq:3-management", DOCKER_KIND_BROKER},
        {"confluentinc/cp-kafka:7.6", DOCKER_KIND_BROKER},
        {"nats:2", DOCKER_KIND_BROKER},
        {"nginx:1.27", DOCKER_KIND_PROXY},
        {"nginxproxy/nginx-proxy", DOCKER_KIND_PROXY},
        {"traefik:v3.1", DOCKER_KIND_PROXY},
        {"caddy:2", DOCKER_KIND_PROXY},
        {"ghcr.io/acme/shop-backend:1.4", DOCKER_KIND_OTHER},
        {"postgres-exporter", DOCKER_KIND_OTHER},
    };
    for (usize i = 0; i < ARRAY_LEN(kinds); i++)
        CHECK_EQ(docker_image_kind(str_from_cstr(kinds[i].image)), kinds[i].kind);
    CHECK_STR(str_from_cstr(docker_kind_name(DOCKER_KIND_BROKER)), S("broker"));
    CHECK_STR(str_from_cstr(docker_kind_name(DOCKER_KIND_OTHER)), S("other"));
    CHECK_EQ(docker_icon(DOCKER_KIND_DATABASE, S("db"), S("postgres")), DOCKER_ICON_DATABASE);
    CHECK_EQ(docker_icon(DOCKER_KIND_OTHER, S("email-worker"), S("x")), DOCKER_ICON_WORKER);
    CHECK_EQ(docker_icon(DOCKER_KIND_OTHER, S("idp"), S("quay.io/keycloak/keycloak:25")),
             DOCKER_ICON_KEY);
    CHECK_EQ(docker_icon(DOCKER_KIND_OTHER, S("backend"), S("x")), DOCKER_ICON_SERVER);
    CHECK_EQ(docker_icon(DOCKER_KIND_OTHER, S("mailhog"), S("mailhog")), DOCKER_ICON_CONTAINER);
    arena_free(a);
}

TEST(docker_topology_projects) {
    Arena *a = arena_new(KB(64));
    TSpec specs[] = {
        {.name = "shop-postgres-1",
         .project = "shop",
         .service = "postgres",
         .config = "/srv/shop/docker-compose.prod.yml,/srv/shop/override.yml",
         .nets = "shop_default"},
        {.name = "shop-backend-1",
         .project = "shop",
         .service = "backend",
         .config = "/srv/shop/docker-compose.prod.yml,/srv/shop/override.yml",
         .nets = "shop_default"},
        {.name = "shop-backend-2",
         .project = "shop",
         .service = "backend",
         .config = "/srv/shop/docker-compose.prod.yml,/srv/shop/override.yml",
         .nets = "shop_default"},
        {.name = "blog-web-1", .project = "blog", .service = "web", .config = "/b/compose.yml"},
        {.name = "loose"},
        {.name = "alpha-x-1", .project = "alpha", .service = "x"},
    };
    TScene sc;
    t_scene(a, specs, ARRAY_LEN(specs), &sc);
    const DockerTopology *t = &sc.t;
    CHECK_EQ(t->project_count, 4);
    CHECK_STR(t->projects[0].title, S("SHOP / PROD"));
    CHECK_STR(t->projects[0].file, S("docker-compose.prod.yml"));
    CHECK_STR(t->projects[1].title, S("alpha"));
    CHECK_STR(t->projects[2].title, S("blog"));
    CHECK_STR(t->projects[3].title, S("Standalone"));
    CHECK(t->projects[3].standalone);
    CHECK_EQ(t->projects[3].member_count, 1);
    CHECK_STR(t->service[t->projects[3].members[0]], S("loose"));
    // Members by service then name.
    CHECK_EQ(t->projects[0].member_count, 3);
    CHECK_STR(sc.c[t->projects[0].members[0]].name, S("shop-backend-1"));
    CHECK_STR(sc.c[t->projects[0].members[1]].name, S("shop-backend-2"));
    CHECK_STR(sc.c[t->projects[0].members[2]].name, S("shop-postgres-1"));
    CHECK_EQ(t->project_of[t_find(&sc, "blog-web-1")], 2);
    CHECK_EQ(t->kind[0], DOCKER_KIND_OTHER);
    CHECK_EQ(t->icon[t_find(&sc, "shop-backend-1")], DOCKER_ICON_SERVER);
    // Nothing at all.
    DockerTopology none;
    docker_topology_build(a, NULL, 0, &none);
    CHECK_EQ(none.project_count, 0);
    arena_free(a);
}

TEST(docker_topology_rules) {
    Arena *a = arena_new(KB(64));
    TSpec specs[] = {
        // Rule 1 and rule 2 both: kept once, with depends_on's label.
        {.name = "shop-backend-1",
         .project = "shop",
         .service = "backend",
         .nets = "shop_default",
         .labels = "com.docker.compose.depends_on=postgres:service_healthy:false",
         .env = "DATABASE_URL=postgres://shop:x@postgres:5432/shop|REDIS_URL=redis://cache:6379/0|"
                "AMQP_URL=amqp://guest:x@shop-rabbitmq-1:5672/|BACKUP=postgres_backup|"
                "MAIL=postgres.example.com|HOSTNAME=backend"},
        {.name = "shop-postgres-1",
         .project = "shop",
         .service = "postgres",
         .image = "postgres:16",
         .nets = "shop_default"},
        {.name = "shop-redis-1",
         .project = "shop",
         .service = "redis",
         .image = "redis:7",
         .nets = "shop_default",
         .aliases = "shop_default=cache"},
        {.name = "shop-rabbitmq-1",
         .project = "shop",
         .service = "rabbitmq",
         .image = "rabbitmq:3-management",
         .nets = "shop_default"},
        {.name = "shop-worker-1",
         .project = "shop",
         .service = "worker",
         .nets = "shop_default",
         .labels = "com.docker.compose.depends_on=rabbitmq:service_started:false,"
                   "postgres:service_started:false|wye.links=billing"},
        // On no shared network: nothing links to it, whatever names it.
        {.name = "shop-billing-1", .project = "shop", .service = "billing", .nets = "billing_net"},
        // Another project with a service of the same name, on its own network.
        {.name = "blog-postgres-1",
         .project = "blog",
         .service = "postgres",
         .image = "postgres:15",
         .nets = "blog_default"},
        {.name = "blog-web-1",
         .project = "blog",
         .service = "web",
         .nets = "blog_default,edge",
         .env = "VIRTUAL_HOST=blog.example.com|DB_HOST=postgres"},
        // Rule 1 does not cross projects, even on a shared network.
        {.name = "other-app-1",
         .project = "other",
         .service = "app",
         .nets = "edge",
         .labels = "com.docker.compose.depends_on=web:service_started:false|"
                   "traefik.enable=true"},
        {.name = "edge-proxy-1",
         .project = "edge",
         .service = "proxy",
         .image = "nginxproxy/nginx-proxy:1.6",
         .nets = "edge"},
        {.name = "edge-traefik-1",
         .project = "edge",
         .service = "traefik",
         .image = "traefik:v3",
         .nets = "edge"},
    };
    TScene sc;
    t_scene(a, specs, ARRAY_LEN(specs), &sc);
    const DockerLink *l = t_link(&sc, "shop-backend-1", "shop-postgres-1");
    CHECK(l && l->rule == DOCKER_LINK_DEPENDS_ON && l->kind == DOCKER_KIND_DATABASE);
    CHECK(l && !strcmp(l->label, "postgres"));
    l = t_link(&sc, "shop-backend-1", "shop-redis-1"); // through its alias
    CHECK(l && l->rule == DOCKER_LINK_ENV && l->kind == DOCKER_KIND_CACHE);
    CHECK(l && !strcmp(l->label, "redis"));
    l = t_link(&sc, "shop-backend-1", "shop-rabbitmq-1"); // through its container name
    CHECK(l && l->rule == DOCKER_LINK_ENV && !strcmp(l->label, "broker"));
    l = t_link(&sc, "shop-worker-1", "shop-rabbitmq-1");
    CHECK(l && l->rule == DOCKER_LINK_DEPENDS_ON && l->kind == DOCKER_KIND_BROKER);
    CHECK(l && !strcmp(l->label, "broker"));
    CHECK(t_link(&sc, "shop-worker-1", "shop-postgres-1") != NULL);
    CHECK(t_link(&sc, "shop-worker-1", "shop-billing-1") == NULL); // wye.links, no network
    CHECK(t_link(&sc, "shop-backend-1", "shop-backend-1") == NULL);
    CHECK(t_link(&sc, "blog-web-1", "blog-postgres-1") != NULL);
    CHECK(t_link(&sc, "blog-web-1", "shop-postgres-1") == NULL);
    CHECK(t_link(&sc, "shop-backend-1", "blog-postgres-1") == NULL);
    CHECK(t_link(&sc, "other-app-1", "blog-web-1") == NULL);
    l = t_link(&sc, "edge-proxy-1", "blog-web-1");
    CHECK(l && l->rule == DOCKER_LINK_PROXY && !strcmp(l->label, "upstream"));
    CHECK(l && l->kind == DOCKER_KIND_OTHER);
    l = t_link(&sc, "edge-traefik-1", "other-app-1");
    CHECK(l && l->rule == DOCKER_LINK_PROXY && !strcmp(l->label, "upstream"));
    CHECK(t_link(&sc, "edge-traefik-1", "blog-web-1") == NULL);
    CHECK(t_link(&sc, "edge-proxy-1", "other-app-1") == NULL);
    // Exactly these links.
    CHECK_EQ(sc.t.link_count, 8);
    for (u32 i = 1; i < sc.t.link_count; i++)
        CHECK(sc.t.links[i - 1].from < sc.t.links[i].from ||
              (sc.t.links[i - 1].from == sc.t.links[i].from &&
               sc.t.links[i - 1].to < sc.t.links[i].to));
    arena_free(a);
}

TEST(docker_topology_label_rule_and_unknown_env) {
    Arena *a = arena_new(KB(64));
    TSpec specs[] = {
        {.name = "app-api-1",
         .project = "app",
         .service = "api",
         .nets = "app_default",
         .labels = "wye.links=search, files"},
        {.name = "app-search-1",
         .project = "app",
         .service = "search",
         .nets = "app_default",
         .image = "opensearchproject/opensearch:2"},
        {.name = "app-files-1", .project = "app", .service = "files", .nets = "app_default"},
        {.name = "app-web-1",
         .project = "app",
         .service = "web",
         .nets = "app_default",
         .env = "API=http://api:8080"},
    };
    TScene sc;
    t_scene(a, specs, ARRAY_LEN(specs), &sc);
    const DockerLink *l = t_link(&sc, "app-api-1", "app-search-1");
    CHECK(l && l->rule == DOCKER_LINK_LABEL && l->kind == DOCKER_KIND_DATABASE);
    l = t_link(&sc, "app-api-1", "app-files-1");
    CHECK(l && l->rule == DOCKER_LINK_LABEL && !strcmp(l->label, "files"));
    CHECK(t_link(&sc, "app-web-1", "app-api-1") != NULL);
    // Without its inspect, a container's environment is not known: no env link.
    sc.nodes[3].inspect = NULL;
    DockerTopology t;
    docker_topology_build(a, sc.nodes, sc.count, &t);
    CHECK_EQ(t.link_count, 2);
    arena_free(a);
}

// --- layout ---------------------------------------------------------------------------------

static u64 g_layout_t_rng = 0x9e3779b97f4a7c15ull;

static u32 layout_t_rand(u32 n) {
    g_layout_t_rng ^= g_layout_t_rng << 13;
    g_layout_t_rng ^= g_layout_t_rng >> 7;
    g_layout_t_rng ^= g_layout_t_rng << 17;
    return n ? (u32)(g_layout_t_rng % n) : 0;
}

static bool layout_t_overlap(LayoutRect a, LayoutRect b) {
    const f32 eps = 0.01f;
    return a.x < b.x + b.w - eps && b.x < a.x + a.w - eps && a.y < b.y + b.h - eps &&
           b.y < a.y + a.h - eps;
}

static bool layout_t_on_border(LayoutPoint p, LayoutRect r) {
    const f32 eps = 0.01f;
    bool in_x = p.x >= r.x - eps && p.x <= r.x + r.w + eps;
    bool in_y = p.y >= r.y - eps && p.y <= r.y + r.h + eps;
    bool on_v = fabsf(p.x - r.x) < eps || fabsf(p.x - (r.x + r.w)) < eps;
    bool on_h = fabsf(p.y - r.y) < eps || fabsf(p.y - (r.y + r.h)) < eps;
    return (on_v && in_y) || (on_h && in_x);
}

// Whether the layout keeps a card where its pin says, as layout.h promises (non-negative,
// bounded; a pin that is not a number does not count).
static bool layout_t_pinned(const LayoutCard *c, f32 *x, f32 *y) {
    if (!c->fixed || !isfinite(c->x) || !isfinite(c->y)) return false;
    *x = c->x < 0 ? 0 : c->x > 1000000.0f ? 1000000.0f : c->x;
    *y = c->y < 0 ? 0 : c->y > 1000000.0f ? 1000000.0f : c->y;
    return true;
}

// Every invariant of the layout; returns the number of failures seen (each also a CHECK).
static int layout_t_check(const LayoutInput *in, const LayoutResult *r) {
    int bad = 0;
#define LAYOUT_T_EXPECT(cond)                                                                      \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            bad++;                                                                                 \
            CHECK(cond);                                                                           \
        }                                                                                          \
    } while (0)
    const f32 eps = 0.01f;
    for (u32 i = 0; i < in->card_count && bad < 5; i++) {
        LayoutRect c = r->cards[i], b = r->boxes[in->cards[i].box];
        LAYOUT_T_EXPECT(c.w == LAYOUT_CARD_W && c.h == LAYOUT_CARD_H);
        LAYOUT_T_EXPECT(c.x >= b.x + LAYOUT_PAD - eps);
        LAYOUT_T_EXPECT(c.y >= b.y + LAYOUT_TITLE + LAYOUT_PAD - eps);
        LAYOUT_T_EXPECT(c.x + c.w <= b.x + b.w - LAYOUT_PAD + eps);
        LAYOUT_T_EXPECT(c.y + c.h <= b.y + b.h - LAYOUT_PAD + eps);
        f32 px, py;
        bool fi = layout_t_pinned(&in->cards[i], &px, &py);
        if (fi) {
            LAYOUT_T_EXPECT(c.x == b.x + LAYOUT_PAD + px);
            LAYOUT_T_EXPECT(c.y == b.y + LAYOUT_TITLE + LAYOUT_PAD + py);
        }
        for (u32 j = i + 1; j < in->card_count; j++) {
            f32 qx, qy;
            // Two pins may be put on top of each other by hand; nothing else may overlap.
            if (fi && layout_t_pinned(&in->cards[j], &qx, &qy)) continue;
            LAYOUT_T_EXPECT(!layout_t_overlap(c, r->cards[j]));
        }
    }
    for (u32 i = 0; i < in->box_count && bad < 5; i++) {
        if (r->boxes[i].w <= 0) continue;
        for (u32 j = i + 1; j < in->box_count; j++)
            if (r->boxes[j].w > 0) LAYOUT_T_EXPECT(!layout_t_overlap(r->boxes[i], r->boxes[j]));
    }
    for (u32 e = 0; e < in->edge_count && bad < 5; e++) {
        LayoutRoute route = r->routes[e];
        u32 from = in->edges[e].from, to = in->edges[e].to;
        if (from == to) {
            LAYOUT_T_EXPECT(route.count == 0);
            LAYOUT_T_EXPECT(layout_label_segment(r, e) == -1);
            continue;
        }
        LAYOUT_T_EXPECT(route.count >= 2);
        LAYOUT_T_EXPECT(route.first + route.count <= r->point_count);
        if (route.count < 2 || route.first + route.count > r->point_count) continue;
        const LayoutPoint *p = r->points + route.first;
        LAYOUT_T_EXPECT(layout_t_on_border(p[0], r->cards[from]));
        LAYOUT_T_EXPECT(layout_t_on_border(p[route.count - 1], r->cards[to]));
        for (u32 k = 0; k + 1 < route.count; k++)
            LAYOUT_T_EXPECT(p[k].x == p[k + 1].x || p[k].y == p[k + 1].y);
        i32 seg = layout_label_segment(r, e);
        LAYOUT_T_EXPECT(seg >= 0 && (u32)seg + 1 < route.count);
    }
#undef LAYOUT_T_EXPECT
    return bad;
}

typedef struct LayoutTScene {
    LayoutCard cards[400];
    LayoutEdge edges[800];
    LayoutInput in;
} LayoutTScene;

// `boxes` boxes of `per_box` cards; each card uses one or two of the next cards of its box,
// and a few use a card of another box.
static void layout_t_scene(LayoutTScene *s, u32 boxes, u32 per_box, u32 cross) {
    memset(s, 0, sizeof *s);
    u32 n = boxes * per_box, m = 0;
    for (u32 i = 0; i < n; i++) s->cards[i] = (LayoutCard){.box = i / per_box};
    for (u32 i = 0; i < n; i++) {
        u32 b = i / per_box, k = i % per_box;
        if (k + 1 < per_box) s->edges[m++] = (LayoutEdge){i, b * per_box + k + 1};
        if (k + 3 < per_box) s->edges[m++] = (LayoutEdge){i, b * per_box + k + 3};
    }
    for (u32 c = 0; c < cross; c++)
        s->edges[m++] = (LayoutEdge){layout_t_rand(n), layout_t_rand(n)};
    s->in = (LayoutInput){.cards = s->cards,
                          .card_count = n,
                          .edges = s->edges,
                          .edge_count = m,
                          .box_count = boxes,
                          .aspect = 1.6f};
}

TEST(docker_layout_random_graphs) {
    Arena *a = arena_new(0);
    LayoutCard cards[80];
    LayoutEdge edges[200];
    int bad = 0;
    for (u32 iter = 0; iter < 400 && bad == 0; iter++) {
        u32 boxes = 1 + layout_t_rand(8);
        u32 n = layout_t_rand(70), m = n ? layout_t_rand(160) : 0;
        for (u32 i = 0; i < n; i++) {
            cards[i] = (LayoutCard){.box = layout_t_rand(boxes)};
            if (layout_t_rand(6) == 0) {
                cards[i].fixed = true;
                cards[i].x = (f32)layout_t_rand(1500);
                cards[i].y = (f32)layout_t_rand(900);
                u32 odd = layout_t_rand(20);
                if (odd == 0) cards[i].x = NAN;
                if (odd == 1) cards[i].y = INFINITY;
                if (odd == 2) cards[i].x = -300;
                if (odd == 3) cards[i].y = 5e9f;
            }
        }
        for (u32 i = 0; i < m; i++) {
            u32 from = layout_t_rand(n);
            // Mostly inside a box, so that cycles and layers happen.
            u32 to = layout_t_rand(n);
            for (u32 t = 0; t < 4 && cards[to].box != cards[from].box; t++) to = layout_t_rand(n);
            edges[i] = (LayoutEdge){from, layout_t_rand(10) == 0 ? from : to};
        }
        LayoutInput in = {.cards = cards,
                          .card_count = n,
                          .edges = edges,
                          .edge_count = m,
                          .box_count = boxes,
                          .aspect = (f32)layout_t_rand(4)};
        LayoutResult r;
        CHECK(layout_compute(a, &in, &r));
        bad += layout_t_check(&in, &r);
        // Empty boxes get an empty rectangle.
        for (u32 b = 0; b < boxes; b++) {
            bool used = false;
            for (u32 i = 0; i < n; i++) used |= cards[i].box == b;
            if (!used) CHECK(r.boxes[b].w == 0 && r.boxes[b].h == 0);
        }
        arena_clear(a);
    }
    arena_free(a);
}

TEST(docker_layout_bench_200) {
    static LayoutTScene s;
    layout_t_scene(&s, 20, 10, 80);
    CHECK(s.in.edge_count >= 380);
    Arena *a = arena_new(0);
    LayoutResult r;
    CHECK(layout_compute(a, &s.in, &r)); // warm up
    arena_clear(a);
    u64 best = UINT64_MAX;
    for (int i = 0; i < 5; i++) {
        u64 t0 = os_now_ns();
        CHECK(layout_compute(a, &s.in, &r));
        u64 dt = os_now_ns() - t0;
        if (dt < best) best = dt;
        if (i < 4) arena_clear(a);
    }
    printf("    layout of 200 cards, 20 boxes, %u links: %.2f ms\n", s.in.edge_count,
           (f64)best / 1e6);
    CHECK(best < 50ull * 1000000ull);
    CHECK_EQ(layout_t_check(&s.in, &r), 0);
    arena_free(a);
}

TEST(docker_layout_layers_and_cycles) {
    static LayoutTScene s;
    memset(&s, 0, sizeof s);
    // A chain 0 -> 1 -> ... -> 9 with a back edge 9 -> 0, and a 2-cycle 10 <-> 11, and a loner.
    for (u32 i = 0; i < 13; i++) s.cards[i] = (LayoutCard){.box = 0};
    u32 m = 0;
    for (u32 i = 0; i + 1 < 10; i++) s.edges[m++] = (LayoutEdge){i, i + 1};
    s.edges[m++] = (LayoutEdge){9, 0};
    s.edges[m++] = (LayoutEdge){10, 11};
    s.edges[m++] = (LayoutEdge){11, 10};
    s.edges[m++] = (LayoutEdge){12, 12};
    LayoutInput in = {
        .cards = s.cards, .card_count = 13, .edges = s.edges, .edge_count = m, .box_count = 1};
    Arena *a = arena_new(0);
    LayoutResult r;
    CHECK(layout_compute(a, &in, &r));
    CHECK_EQ(layout_t_check(&in, &r), 0);
    // Users above what they use, one layer apart.
    for (u32 i = 0; i + 1 < 10; i++)
        CHECK(r.cards[i + 1].y == r.cards[i].y + LAYOUT_CARD_H + LAYOUT_GAP_Y);
    CHECK(r.cards[11].y > r.cards[10].y);
    // The card with only a link to itself goes in the last row, below every layer.
    CHECK(r.cards[12].y > r.cards[9].y);
    // A straight drop between two cards above each other.
    CHECK_EQ(r.routes[0].count, 2);
    arena_free(a);
}

TEST(docker_layout_pins_kept) {
    static LayoutTScene s;
    layout_t_scene(&s, 3, 8, 6);
    Arena *a = arena_new(0);
    LayoutResult r;
    CHECK(layout_compute(a, &s.in, &r));
    // Pins in the middle of where the free cards were, and one overlapping another pin.
    s.cards[3] = (LayoutCard){.box = 0, .fixed = true, .x = 120, .y = 150};
    s.cards[9] = (LayoutCard){.box = 1, .fixed = true, .x = 0, .y = 0};
    s.cards[10] = (LayoutCard){.box = 1, .fixed = true, .x = 600, .y = 40};
    s.cards[20] = (LayoutCard){.box = 2, .fixed = true, .x = -50, .y = 20};
    CHECK(layout_compute(a, &s.in, &r));
    CHECK_EQ(layout_t_check(&s.in, &r), 0);
    LayoutRect b0 = r.boxes[0], b2 = r.boxes[2];
    CHECK(r.cards[3].x == b0.x + LAYOUT_PAD + 120);
    CHECK(r.cards[3].y == b0.y + LAYOUT_TITLE + LAYOUT_PAD + 150);
    // A negative pin is clamped into the content area.
    CHECK(r.cards[20].x == b2.x + LAYOUT_PAD);
    arena_free(a);
}

TEST(docker_layout_stable_box) {
    static LayoutTScene s;
    layout_t_scene(&s, 2, 9, 4);
    Arena *a = arena_new(0);
    // The inside of box 0, alone.
    LayoutEdge inner[64];
    u32 m = 0;
    for (u32 i = 0; i < s.in.edge_count; i++)
        if (s.edges[i].from < 9 && s.edges[i].to < 9) inner[m++] = s.edges[i];
    LayoutPoint pos[9], again[9];
    f32 w, h, w2, h2;
    CHECK(layout_box(a, s.cards, 9, inner, m, pos, &w, &h));
    CHECK(w > 0 && h > 0);
    // Kept as it was: every card fixed where it is gives the same positions, inside and in the
    // whole graph.
    LayoutCard kept[9];
    for (u32 i = 0; i < 9; i++)
        kept[i] = (LayoutCard){.box = 0, .fixed = true, .x = pos[i].x, .y = pos[i].y};
    CHECK(layout_box(a, kept, 9, inner, m, again, &w2, &h2));
    CHECK(memcmp(pos, again, sizeof pos) == 0);
    CHECK(w == w2 && h == h2);
    memcpy(s.cards, kept, sizeof kept);
    LayoutResult r;
    CHECK(layout_compute(a, &s.in, &r));
    CHECK_EQ(layout_t_check(&s.in, &r), 0);
    for (u32 i = 0; i < 9; i++) {
        CHECK(r.cards[i].x == r.boxes[0].x + LAYOUT_PAD + pos[i].x);
        CHECK(r.cards[i].y == r.boxes[0].y + LAYOUT_TITLE + LAYOUT_PAD + pos[i].y);
    }
    arena_free(a);
}

TEST(docker_layout_deterministic) {
    static LayoutTScene s;
    layout_t_scene(&s, 7, 12, 30);
    s.cards[5].fixed = true;
    s.cards[5].x = 300;
    s.cards[5].y = 10;
    Arena *a = arena_new(0), *b = arena_new(0);
    LayoutResult r1, r2;
    CHECK(layout_compute(a, &s.in, &r1));
    CHECK(layout_compute(b, &s.in, &r2));
    CHECK(memcmp(r1.boxes, r2.boxes, s.in.box_count * sizeof *r1.boxes) == 0);
    CHECK(memcmp(r1.cards, r2.cards, s.in.card_count * sizeof *r1.cards) == 0);
    CHECK(memcmp(r1.routes, r2.routes, s.in.edge_count * sizeof *r1.routes) == 0);
    CHECK_EQ(r1.point_count, r2.point_count);
    CHECK(memcmp(r1.points, r2.points, r1.point_count * sizeof *r1.points) == 0);
    CHECK(memcmp(&r1.content, &r2.content, sizeof r1.content) == 0);
    arena_free(a);
    arena_free(b);
}

TEST(docker_layout_invalid_input) {
    Arena *a = arena_new(0);
    LayoutCard cards[2] = {{.box = 0}, {.box = 3}};
    LayoutEdge edges[1] = {{0, 5}};
    LayoutResult r;
    LayoutInput in = {.cards = cards, .card_count = 2, .box_count = 2};
    CHECK(!layout_compute(a, &in, &r)); // a card's box out of range
    cards[1].box = 1;
    CHECK(layout_compute(a, &in, &r));
    in.edges = edges;
    in.edge_count = 1;
    CHECK(!layout_compute(a, &in, &r)); // an edge's card out of range
    in.edge_count = LAYOUT_MAX_EDGES + 1;
    CHECK(!layout_compute(a, &in, &r));
    in.edge_count = 0;
    in.card_count = LAYOUT_MAX_CARDS + 1;
    CHECK(!layout_compute(a, &in, &r));
    in.card_count = 0;
    in.box_count = 0;
    CHECK(layout_compute(a, &in, &r)); // nothing at all is fine
    CHECK(r.content.w == 0 && r.content.h == 0);
    LayoutPoint pos[2];
    f32 w, h;
    CHECK(!layout_box(a, cards, 2, edges, 1, pos, &w, &h));
    CHECK(layout_box(a, cards, 0, NULL, 0, pos, &w, &h));
    CHECK(w == 0 && h == 0);
    arena_free(a);
}

TEST(docker_layout_label_segment) {
    LayoutPoint points[6] = {{0, 0}, {0, 10}, {50, 10}, {50, 15}, {0, 0}, {0, 3}};
    LayoutRoute routes[3] = {{0, 4}, {4, 2}, {6, 0}};
    LayoutResult r = {.routes = routes, .points = points, .point_count = 6};
    CHECK_EQ(layout_label_segment(&r, 0), 1);
    CHECK_EQ(layout_label_segment(&r, 1), 0);
    CHECK_EQ(layout_label_segment(&r, 2), -1);
    // Links out of the same side of a card leave from different points.
    LayoutCard cards[3] = {{.box = 0}, {.box = 0}, {.box = 0}};
    LayoutEdge edges[2] = {{0, 1}, {0, 2}};
    LayoutInput in = {
        .cards = cards, .card_count = 3, .edges = edges, .edge_count = 2, .box_count = 1};
    Arena *a = arena_new(0);
    LayoutResult l;
    CHECK(layout_compute(a, &in, &l));
    CHECK_EQ(layout_t_check(&in, &l), 0);
    LayoutPoint s0 = l.points[l.routes[0].first], s1 = l.points[l.routes[1].first];
    CHECK(s0.y == s1.y && fabsf(s0.x - s1.x) == LAYOUT_PORT_GAP);
    arena_free(a);
}

// The layout of a topology: one box per project, one card per container, one edge per link.
static void topo_layout_check(Arena *a, const DockerTopology *t) {
    LayoutCard *cards = arena_alloc_n(a, LayoutCard, t->node_count + 1);
    LayoutEdge *edges = arena_alloc_n(a, LayoutEdge, t->link_count + 1);
    for (u32 i = 0; i < t->node_count; i++) cards[i].box = t->project_of[i];
    for (u32 i = 0; i < t->link_count; i++)
        edges[i] = (LayoutEdge){t->links[i].from, t->links[i].to};
    LayoutInput in = {.cards = cards,
                      .card_count = t->node_count,
                      .edges = edges,
                      .edge_count = t->link_count,
                      .box_count = t->project_count};
    LayoutResult r;
    CHECK(layout_compute(a, &in, &r));
    CHECK_EQ(layout_t_check(&in, &r), 0);
}

TEST(docker_generated_scene) {
    DockerMachine m = {0};
    docker_machine_generate(&m, 20, 10, 1000000000ull);
    Arena *a = arena_new(MB(1));
    DockerNode *nodes = arena_alloc_n(a, DockerNode, m.entries.len);
    for (usize i = 0; i < m.entries.len; i++)
        nodes[i] = (DockerNode){&m.entries.items[i]->c, m.entries.items[i]->inspect,
                                str_from_cstr(m.entries.items[i]->pod)};
    DockerTopology t;
    u64 t0 = os_now_ns();
    docker_topology_build(a, nodes, (u32)m.entries.len, &t);
    u64 t1 = os_now_ns();
    CHECK_EQ(t.project_count, 20);
    CHECK_STR(t.projects[0].title, S("PROJECT01 / PROD"));
    // Every project: the proxy routes to web and api, web and api use the stores, the worker
    // depends on the broker.
    CHECK(t.link_count >= 20 * 10);
    u32 proxy = 0, broker = 0;
    for (u32 i = 0; i < t.link_count; i++) {
        proxy += t.links[i].rule == DOCKER_LINK_PROXY;
        broker += !strcmp(t.links[i].label, "broker");
        CHECK_EQ(t.project_of[t.links[i].from], t.project_of[t.links[i].to]);
    }
    CHECK_EQ(proxy, 40);
    CHECK(broker >= 60);
    topo_layout_check(a, &t);
    printf("     topology of 200 containers: %.2f ms, %u links\n", (double)(t1 - t0) / 1e6,
           t.link_count);
    arena_free(a);
    docker_machine_free(&m);
}

// --- captured replies ------------------------------------------------------------------------

static Str read_data(Arena *a, const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/docker/%s", WYE_TEST_DATA_DIR, name);
    Str s = {0};
    CHECK(os_read_file(a, path, &s));
    return s;
}

static const DockerContainer *by_name_in(const DockerContainer *list, u32 n, const char *name) {
    for (u32 i = 0; i < n; i++)
        if (str_eq(list[i].name, str_from_cstr(name))) return &list[i];
    return NULL;
}

TEST(docker_decode_captured_lists) {
    Arena *a = arena_new(KB(64));
    DockerContainer *list;
    u32 n;
    Str err = {0};
    Str json = read_data(a, "list.json");
    CHECK(docker_decode_list(a, json, &list, &n, &err));
    CHECK_EQ(n, 5);
    const DockerContainer *web = by_name_in(list, n, "myapp-web-1");
    CHECK(web != NULL);
    if (web) {
        CHECK_EQ(web->id.len, 64);
        CHECK_EQ(web->state, DOCKER_RUNNING);
        CHECK_EQ(web->port_count, 2); // the same port for IPv4 and IPv6
        CHECK_EQ(web->ports[0].public_port, 3000);
        Str v;
        CHECK(docker_label(web, "com.docker.compose.depends_on", &v));
        CHECK_STR(v, S("db:service_healthy:false,cache:service_started:false"));
        CHECK(web->mount_count >= 1);
        CHECK_STR(web->mounts[0].type, S("bind"));
    }
    const DockerContainer *cache = by_name_in(list, n, "myapp-cache-1");
    CHECK(cache && cache->state == DOCKER_EXITED);
    const DockerContainer *db = by_name_in(list, n, "myapp-db-1");
    CHECK(db && db->port_count == 1 && db->ports[0].public_port == 0);
    const DockerContainer *hopper = by_name_in(list, n, "vibrant_hopper");
    CHECK(hopper && !docker_label(hopper, "com.docker.compose.project", NULL));
    // Truncated anywhere: refused, never a crash.
    for (usize cut = 0; cut < json.len; cut += 97)
        CHECK(!docker_decode_list(a, str_sub(json, 0, cut), &list, &n, NULL));

    json = read_data(a, "list_linux.json");
    CHECK(docker_decode_list(a, json, &list, &n, &err));
    CHECK_EQ(n, 3);
    const DockerContainer *api = by_name_in(list, n, "billing-api-1");
    CHECK(api && api->network_count == 2);
    CHECK(api && api->port_count == 2);
    const DockerContainer *pg = by_name_in(list, n, "billing-pg-1");
    CHECK(pg && pg->port_count == 0);
    const DockerContainer *node = by_name_in(list, n, "node-exporter");
    CHECK(node && node->network_count == 1 && str_eq(node->networks[0].name, S("host")));
    arena_free(a);
}

TEST(docker_decode_captured_inspect) {
    Arena *a = arena_new(KB(64));
    Str json = read_data(a, "inspect.json");
    DockerInspect in;
    Str err = {0};
    CHECK(docker_decode_inspect(a, json, &in, &err));
    CHECK_EQ(in.id.len, 64);
    CHECK_EQ(in.env_count, 7);
    CHECK_STR(in.env[0].name, S("DATABASE_URL"));
    CHECK_STR(in.env[0].value, S("postgres://app:placeholder-db@db:5432/app"));
    bool empty = false;
    for (u32 i = 0; i < in.env_count; i++)
        if (str_eq(in.env[i].name, S("EMPTY"))) empty = in.env[i].value.len == 0;
    CHECK(empty);
    CHECK_EQ(in.health, DOCKER_HEALTH_HEALTHY);
    CHECK_STR(str_trim(in.health_log), S("{\"status\":\"ok\"}"));
    CHECK_STR(in.health_test, S("curl -fsS http://localhost:3000/health || exit 1"));
    CHECK_EQ(in.memory_limit, 536870912);
    CHECK_EQ(in.nano_cpus, 1500000000);
    CHECK_STR(in.restart_policy, S("unless-stopped"));
    CHECK_STR(in.command, S("docker-entrypoint.sh npm start"));
    CHECK_STR(in.created, S("2024-12-09T10:40:00.123456789Z"));
    CHECK_STR(in.started_at, S("2024-12-09T10:40:01.987654321Z"));
    CHECK(!in.tty);
    CHECK_EQ(in.network_count, 2);
    bool www = false;
    for (u32 i = 0; i < in.network_count; i++)
        for (u32 k = 0; k < in.networks[i].alias_count; k++)
            www |= str_eq(in.networks[i].name, S("shared_edge")) &&
                   str_eq(in.networks[i].aliases[k], S("www"));
    CHECK(www);
    for (usize cut = 0; cut < json.len; cut += 61)
        CHECK(!docker_decode_inspect(a, str_sub(json, 0, cut), &in, NULL));
    arena_free(a);
}

TEST(docker_decode_captured_stats_events_version) {
    Arena *a = arena_new(KB(64));
    DockerStats v2, v1;
    CHECK(docker_decode_stats(a, read_data(a, "stats_v2.json"), &v2, NULL));
    CHECK(v2.valid);
    CHECK_EQ(v2.cpu_total, 5000000000ull);
    CHECK_EQ(v2.system, 100000000000ull);
    CHECK_EQ(v2.online_cpus, 8);
    CHECK_EQ(v2.memory_limit, 8346034176ull);
    CHECK_EQ(docker_memory_bytes(&v2), 167772160);
    // Against the precpu sample of the same reply: 0.1e9 / 1e9 * 8 * 100.
    DockerStats pre = {.cpu_total = 4900000000ull, .system = 99000000000ull, .valid = true};
    CHECK(fabs(docker_cpu_percent(&pre, &v2) - 80.0) < 1e-9);
    CHECK(docker_decode_stats(a, read_data(a, "stats_v1.json"), &v1, NULL));
    CHECK(v1.valid);
    CHECK_EQ(v1.online_cpus, 4); // from percpu_usage
    CHECK_EQ(docker_memory_bytes(&v1), 83886080);

    Str lines = read_data(a, "events.ndjson");
    DockerEventKind want[] = {DOCKER_EV_START, DOCKER_EV_HEALTH,  DOCKER_EV_STOP,
                              DOCKER_EV_DIE,   DOCKER_EV_DESTROY, DOCKER_EV_RENAME};
    u32 n = 0;
    while (lines.len) {
        usize nl = str_find_char(lines, '\n');
        Str line = nl == STR_NPOS ? lines : str_sub(lines, 0, nl);
        lines = nl == STR_NPOS ? (Str){0} : str_sub(lines, nl + 1, lines.len);
        if (str_trim(line).len == 0) continue;
        DockerEvent ev;
        CHECK(docker_decode_event(a, line, &ev, NULL));
        if (n < ARRAY_LEN(want)) CHECK_EQ(ev.kind, want[n]);
        if (n == 0) {
            CHECK_EQ(ev.time, 1733748001);
            CHECK_EQ(ev.time_nano, 1733748001123456789ll);
            CHECK_STR(ev.name, S("myapp-web-1"));
        }
        if (n == 1) CHECK_STR(ev.action, S("health_status: healthy"));
        if (n == 5) {
            CHECK_EQ(ev.id.len, 64); // from Actor.ID alone
            CHECK_STR(ev.name, S("web-proxy"));
        }
        n++;
    }
    CHECK_EQ(n, 6);

    DockerVersion v;
    CHECK(docker_decode_version(a, read_data(a, "version.json"), &v, NULL));
    CHECK_STR(v.version, S("27.3.1"));
    CHECK_STR(v.api_version, S("1.47"));
    CHECK_EQ(v.api_major, 1);
    CHECK_EQ(v.api_minor, 47);
    CHECK_STR(v.os, S("linux"));
    CHECK(docker_api_supported(&v));
    arena_free(a);
}

// --- the engine against fake_docker
// ---------------------------------------------------------------

typedef struct FakeDocker {
    TempTree t;
    Process *process;
    char socket[128];
    char count_file[128];
} FakeDocker;

static const char k_small_scene[] =
    "{\"containers\": ["
    "{\"name\": \"t-web-1\", \"project\": \"t\", \"service\": \"web\", \"image\": \"nginx:1.27\","
    " \"ports\": [[80, 8080]], \"env\": [\"API=http://api:9000\"], \"cpu\": 20, \"memory_mb\": 50},"
    "{\"name\": \"t-api-1\", \"project\": \"t\", \"service\": \"api\", \"image\": \"x/api:1\","
    " \"depends_on\": [\"db\"], \"env\": [\"DATABASE_URL=postgres://u:smoke-secret@db:5432/x\"],"
    " \"cpu\": 40, \"memory_mb\": 120},"
    "{\"name\": \"t-db-1\", \"project\": \"t\", \"service\": \"db\", \"image\": \"postgres:16\","
    " \"cpu\": 5, \"memory_mb\": 80},"
    "{\"name\": \"lonely\", \"image\": \"busybox\", \"state\": \"exited\"}"
    "], \"events\": [%s]}";

// Starts the fake with a scenario (a file under tests/data/docker, or text when it starts with
// '{') and extra arguments ending with NULL.
static bool fake_start(FakeDocker *f, const char *scenario, ...) {
    memset(f, 0, sizeof *f);
    tree_new(&f->t);
    snprintf(f->socket, sizeof f->socket, "%s/s", f->t.root);
    snprintf(f->count_file, sizeof f->count_file, "%s/count", f->t.root);
    array_push(&f->t.made, strdup(f->socket));
    array_push(&f->t.made, strdup(f->count_file));
    char path[512];
    if (scenario[0] == '{') {
        tree_file(&f->t, "scene.json", scenario);
        snprintf(path, sizeof path, "%s/scene.json", f->t.root);
    } else {
        snprintf(path, sizeof path, "%s/docker/%s", WYE_TEST_DATA_DIR, scenario);
    }
    char *argv[32] = {WYE_FAKE_DOCKER, "--socket",   f->socket, "--scenario", path,
                      "--count-file",  f->count_file};
    int argc = 7;
    va_list ap;
    va_start(ap, scenario);
    for (const char *s; (s = va_arg(ap, const char *)) && argc < 31;) argv[argc++] = (char *)s;
    va_end(ap);
    argv[argc] = NULL;
    f->process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f->process != NULL);
    ByteBuf out = {0};
    for (int i = 0; f->process && i < 5000 && !(out.len && out.items[out.len - 1] == '\n'); i++) {
        channel_receive(process_channel(f->process), &out);
        os_sleep_ms(1);
    }
    bool ready = out.len >= 6 && !memcmp(out.items, "ready\n", 6);
    CHECK(ready);
    array_free(&out);
    return ready;
}

// Stops the fake; returns the number of requests it served.
static long fake_stop(FakeDocker *f) {
    long count = -1;
    if (f->process) process_stop(f->process, 2000);
    Arena *a = arena_new(KB(4));
    Str s;
    if (os_read_file(a, f->count_file, &s)) count = atol(str_cstr(a, s));
    arena_free(a);
    tree_free(&f->t);
    return count;
}

static DockerEngine *engine_on(const FakeDocker *f, u32 idle_ms, u32 retry_ms) {
    DockerEngineOptions o = {.socket = f->socket,
                             .stats = true,
                             .stats_interval_ms = 1000,
                             .events_idle_ms = idle_ms,
                             .retry_min_ms = retry_ms,
                             .retry_max_ms = retry_ms * 4};
    return docker_engine_new(&o, NULL, NULL);
}

typedef bool (*EngineCond)(DockerEngine *e, void *arg);

// Polls the engine as the main loop would, until cond or the time is up.
static bool pump(DockerEngine *e, u32 ms, EngineCond cond, void *arg) {
    u64 end = os_now_ns() + (u64)ms * 1000000ull;
    while (os_now_ns() < end) {
        docker_engine_poll(e, os_now_ns());
        if (cond && cond(e, arg)) return true;
        os_sleep_ms(5);
    }
    return cond ? cond(e, arg) : true;
}

// Ready, the list in, and every container inspected.
static bool all_known(DockerEngine *e, void *arg) {
    u32 want = (u32)(uintptr_t)arg;
    DockerMachine *m = docker_engine_machine(e);
    if (docker_engine_state(e) != DOCKER_READY || m->entries.len != want) return false;
    for (usize i = 0; i < m->entries.len; i++)
        if (!m->entries.items[i]->inspect) return false;
    return docker_engine_listening(e);
}

static DockerEntry *entry_named(DockerEngine *e, const char *name) {
    DockerMachine *m = docker_engine_machine(e);
    for (usize i = 0; i < m->entries.len; i++)
        if (str_eq(m->entries.items[i]->c.name, str_from_cstr(name))) return m->entries.items[i];
    return NULL;
}

static void show_all(DockerEngine *e) {
    DockerMachine *m = docker_engine_machine(e);
    Str ids[64];
    u32 n = 0;
    for (usize i = 0; i < m->entries.len && n < 64; i++) ids[n++] = m->entries.items[i]->c.id;
    docker_engine_set_visible(e, ids, n);
}

static bool stats_known(DockerEngine *e, void *arg) {
    UNUSED(arg);
    DockerMachine *m = docker_engine_machine(e);
    for (usize i = 0; i < m->entries.len; i++) {
        const DockerEntry *en = m->entries.items[i];
        if (en->c.state == DOCKER_RUNNING && en->cpu < 0) return false;
    }
    return true;
}

TEST(docker_engine_list_inspect_stats) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene, "");
    FakeDocker f;
    if (!fake_start(&f, scene, NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 100);
    CHECK_EQ(docker_engine_requests(e), 1); // the ping, nothing else yet
    CHECK_EQ(docker_engine_state(e), DOCKER_CONNECTING);
    CHECK(docker_engine_busy(e));
    CHECK(docker_engine_version(e) == NULL);
    CHECK(pump(e, 3000, all_known, (void *)(uintptr_t)4));
    // Every container listed and inspected, no stats asked yet: nothing more is to come.
    CHECK(!docker_engine_busy(e));
    const DockerVersion *v = docker_engine_version(e);
    CHECK(v && v->api_major == 1 && v->api_minor == 47);
    CHECK_STR(str_from_cstr(docker_engine_error(e)), S(""));
    DockerEntry *api = entry_named(e, "t-api-1");
    CHECK(api && api->inspect && api->inspect->env_count >= 1);
    CHECK(api && str_eq(api->c.image, S("x/api:1")));
    DockerEntry *web = entry_named(e, "t-web-1");
    CHECK(web && web->c.port_count >= 1 && web->c.ports[0].public_port == 8080);
    u32 running, total;
    docker_machine_counts(docker_engine_machine(e), &running, &total);
    CHECK_EQ(running, 3);
    CHECK_EQ(total, 4);
    show_all(e);
    CHECK(pump(e, 3500, stats_known, NULL));
    api = entry_named(e, "t-api-1");
    // The fake's counters grow so that the share is the scenario's: 40 %.
    CHECK(api && api->cpu > 30 && api->cpu < 50);
    CHECK(api && api->memory == 120ull << 20);
    CHECK(api && api->ring_count >= 2);
    DockerEntry *lonely = entry_named(e, "lonely");
    CHECK(lonely && lonely->cpu < 0 && lonely->ring_count == 0); // stopped: never asked
    CHECK(docker_engine_peak_in_flight(e) <= DOCKER_MAX_IN_FLIGHT);
    CHECK(docker_engine_wait_ms(e, 5000, os_now_ns()) <= 5000);
    u64 sent = docker_engine_requests(e);
    docker_engine_free(e);
    os_sleep_ms(50);
    long served = fake_stop(&f);
    // Nothing after free: the fake saw at most what the engine started.
    CHECK(served > 0 && (u64)served <= sent);
}

static bool state_is(DockerEngine *e, void *arg) {
    DockerEntry *en = entry_named(e, ((const char **)arg)[0]);
    return en && !strcmp(docker_state_name(en->c.state), ((const char **)arg)[1]);
}

static bool take_notice(DockerEngine *e, DockerNotice *n, u32 ms) {
    u64 end = os_now_ns() + (u64)ms * 1000000ull;
    while (os_now_ns() < end) {
        docker_engine_poll(e, os_now_ns());
        if (docker_engine_notice(e, n)) return true;
        os_sleep_ms(5);
    }
    return false;
}

TEST(docker_engine_actions_and_events) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene, "");
    FakeDocker f;
    if (!fake_start(&f, scene, NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 100);
    CHECK(pump(e, 3000, all_known, (void *)(uintptr_t)4));
    Arena *ids = arena_new(KB(1));
    DockerEntry *api = entry_named(e, "t-api-1");
    Str id = api ? str_dup(ids, api->c.id) : S("none");
    u64 t0 = os_now_ns();
    docker_engine_action(e, DOCKER_ACT_STOP, id);
    const char *exited[] = {"t-api-1", "exited"};
    CHECK(pump(e, 1000, state_is, exited));
    double ms = (double)(os_now_ns() - t0) / 1e6;
    CHECK(ms < 1000);
    api = entry_named(e, "t-api-1");
    CHECK(api && api->flash == DOCKER_FLASH_STOP);
    CHECK(api && api->event_count >= 1);
    DockerNotice n;
    CHECK(take_notice(e, &n, 1000));
    CHECK(n.kind == DOCKER_NOTICE_ACTION && n.action == DOCKER_ACT_STOP && n.ok);
    // Stopping it again: 304, still fine.
    docker_engine_action(e, DOCKER_ACT_STOP, id);
    CHECK(take_notice(e, &n, 1000));
    CHECK(n.ok);
    docker_engine_action(e, DOCKER_ACT_START, id);
    const char *running[] = {"t-api-1", "running"};
    CHECK(pump(e, 1000, state_is, running));
    CHECK(take_notice(e, &n, 1000) && n.ok && n.action == DOCKER_ACT_START);
    // Removing a running container is refused by the daemon, with its reason.
    docker_engine_action(e, DOCKER_ACT_REMOVE, id);
    CHECK(take_notice(e, &n, 1000));
    CHECK(!n.ok && n.action == DOCKER_ACT_REMOVE && strstr(n.message, "running") != NULL);
    CHECK(entry_named(e, "t-api-1") != NULL);
    // A stopped one goes, and the list follows.
    DockerEntry *lonely = entry_named(e, "lonely");
    Str lid = lonely ? str_dup(ids, lonely->c.id) : S("none");
    docker_engine_action(e, DOCKER_ACT_REMOVE, lid);
    CHECK(take_notice(e, &n, 1000) && n.ok);
    CHECK(pump(e, 1000, all_known, (void *)(uintptr_t)3));
    // Ids that would change the path are refused before anything is sent.
    u64 before = docker_engine_requests(e);
    docker_engine_action(e, DOCKER_ACT_STOP, S("../../version"));
    CHECK(docker_engine_notice(e, &n) && !n.ok);
    docker_engine_action(e, DOCKER_ACT_STOP, S("a/b"));
    CHECK(docker_engine_notice(e, &n) && !n.ok);
    docker_engine_poll(e, os_now_ns());
    CHECK_EQ(docker_engine_requests(e), before);
    CHECK_STR(str_from_cstr(docker_action_name(DOCKER_ACT_RESTART)), S("restart"));
    arena_free(ids);
    docker_engine_free(e);
    fake_stop(&f);
}

static u32 notes_of(DockerEngine *e, const char *name, const char *action) {
    DockerEntry *en = entry_named(e, name);
    u32 n = 0;
    for (u32 i = 0; en && i < en->event_count; i++) n += !strcmp(en->events[i].action, action);
    return n;
}

static bool events_seen(DockerEngine *e, void *arg) {
    UNUSED(arg);
    return notes_of(e, "t-web-1", "restart") && notes_of(e, "t-db-1", "pause") &&
           notes_of(e, "t-api-1", "restart") && notes_of(e, "t-db-1", "unpause");
}

// The stream ends every 250 ms (as a daemon may) and the scenario's events fall before, during
// and after the reopenings: each is seen, once.
TEST(docker_engine_events_reopened) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene,
             "{\"after_ms\": 300, \"container\": \"t-web-1\", \"action\": \"restart\"},"
             "{\"after_ms\": 520, \"container\": \"t-db-1\", \"action\": \"pause\"},"
             "{\"after_ms\": 700, \"container\": \"t-api-1\", \"action\": \"restart\"},"
             "{\"after_ms\": 950, \"container\": \"t-db-1\", \"action\": \"unpause\"}");
    FakeDocker f;
    if (!fake_start(&f, scene, "--hangup-events", "250", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 60);
    CHECK(pump(e, 3000, events_seen, NULL));
    pump(e, 300, NULL, NULL);
    CHECK_EQ(notes_of(e, "t-web-1", "restart"), 1);
    CHECK_EQ(notes_of(e, "t-db-1", "pause"), 1);
    CHECK_EQ(notes_of(e, "t-api-1", "restart"), 1);
    CHECK_EQ(notes_of(e, "t-db-1", "unpause"), 1);
    CHECK_EQ(docker_engine_state(e), DOCKER_READY);
    docker_engine_free(e);
    fake_stop(&f);
}

// A silent stream ends by the client's idle timeout and is opened again at once.
TEST(docker_engine_events_idle) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene,
             "{\"after_ms\": 450, \"container\": \"t-web-1\", \"action\": \"restart\"},"
             "{\"after_ms\": 700, \"container\": \"t-db-1\", \"action\": \"pause\"},"
             "{\"after_ms\": 701, \"container\": \"t-api-1\", \"action\": \"restart\"},"
             "{\"after_ms\": 900, \"container\": \"t-db-1\", \"action\": \"unpause\"}");
    FakeDocker f;
    if (!fake_start(&f, scene, NULL)) return;
    DockerEngine *e = engine_on(&f, 120, 1000);
    CHECK(pump(e, 3000, events_seen, NULL));
    pump(e, 200, NULL, NULL);
    CHECK_EQ(notes_of(e, "t-web-1", "restart"), 1);
    CHECK_EQ(notes_of(e, "t-db-1", "pause"), 1);
    CHECK_EQ(notes_of(e, "t-api-1", "restart"), 1);
    docker_engine_free(e);
    fake_stop(&f);
}

static bool failed_once(DockerEngine *e, void *arg) {
    if (docker_engine_state(e) == DOCKER_FAILED) {
        *(bool *)arg = true;
        CHECK(docker_engine_error(e)[0] != 0);
    }
    return false;
}

TEST(docker_engine_daemon_hangs_up) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene, "");
    FakeDocker f;
    // The second request (the version) is dropped with every connection.
    if (!fake_start(&f, scene, "--hangup-after", "2", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 50);
    bool failed = false;
    pump(e, 300, failed_once, &failed);
    CHECK(failed);
    CHECK(pump(e, 3000, all_known, (void *)(uintptr_t)4));
    docker_engine_free(e);
    fake_stop(&f);
}

static bool error_noticed(DockerEngine *e, void *arg) {
    DockerNotice n;
    while (docker_engine_notice(e, &n))
        if (n.kind == DOCKER_NOTICE_ERROR) *(bool *)arg = true;
    return *(bool *)arg;
}

TEST(docker_engine_reply_cut) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene, "");
    FakeDocker f;
    if (!fake_start(&f, scene, "--cut", "/containers/json", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 50);
    bool noticed = false;
    CHECK(pump(e, 2000, error_noticed, &noticed));
    // The machine stays as it was (empty), the engine connected, and the list is asked again.
    CHECK_EQ(docker_engine_state(e), DOCKER_READY);
    CHECK_EQ(docker_engine_machine(e)->entries.len, 0);
    u64 before = docker_engine_requests(e);
    pump(e, 300, NULL, NULL);
    CHECK(docker_engine_requests(e) > before);
    docker_engine_free(e);
    fake_stop(&f);
}

static bool settled(DockerEngine *e, void *arg) {
    UNUSED(arg);
    DockerEngineState s = docker_engine_state(e);
    return s == DOCKER_TOO_OLD || s == DOCKER_FAILED;
}

TEST(docker_engine_too_old_and_absent) {
    char scene[2048];
    snprintf(scene, sizeof scene, k_small_scene, "");
    FakeDocker f;
    if (!fake_start(&f, scene, "--api", "1.40", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 50);
    CHECK(pump(e, 2000, settled, NULL));
    CHECK_EQ(docker_engine_state(e), DOCKER_TOO_OLD);
    CHECK(strstr(docker_engine_error(e), "1.40") != NULL);
    // Not retried.
    u64 n = docker_engine_requests(e);
    pump(e, 200, NULL, NULL);
    CHECK_EQ(docker_engine_requests(e), n);
    CHECK_EQ(docker_engine_machine(e)->entries.len, 0);
    docker_engine_free(e);
    fake_stop(&f);

    // Nothing listens: failed, with the path, and tried again.
    DockerEngineOptions o = {.socket = "/tmp/wye-no-such-docker.sock", .retry_min_ms = 50};
    e = docker_engine_new(&o, NULL, NULL);
    CHECK(pump(e, 2000, settled, NULL));
    CHECK_EQ(docker_engine_state(e), DOCKER_FAILED);
    CHECK(strstr(docker_engine_error(e), "/tmp/wye-no-such-docker.sock") != NULL);
    CHECK(strstr(docker_engine_error(e), "not seem to be running") != NULL);
    n = docker_engine_requests(e);
    pump(e, 300, NULL, NULL);
    CHECK(docker_engine_requests(e) > n);
    docker_engine_free(e);
}

TEST(docker_engine_in_flight_bound) {
    FakeDocker f;
    if (!fake_start(&f, "demo.json", "--delay-ms", "60", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 100);
    CHECK(pump(e, 4000, all_known, (void *)(uintptr_t)34));
    show_all(e);
    pump(e, 400, NULL, NULL);
    CHECK(docker_engine_peak_in_flight(e) <= DOCKER_MAX_IN_FLIGHT);
    CHECK(docker_engine_peak_in_flight(e) >= 4);
    CHECK(docker_engine_requests(e) > 34 + 8);
    docker_engine_free(e);
    fake_stop(&f);
}

static int cmp_lines(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// The scene of the demo through the whole path: the fake, the engine, the topology. Its boxes
// and links are those of demo.expected, and it lays out with every invariant.
TEST(docker_demo_topology) {
    FakeDocker f;
    if (!fake_start(&f, "demo.json", NULL)) return;
    DockerEngine *e = engine_on(&f, 0, 100);
    CHECK(pump(e, 4000, all_known, (void *)(uintptr_t)34));
    DockerMachine *m = docker_engine_machine(e);
    Arena *a = arena_new(KB(256));
    u32 n = (u32)m->entries.len;
    DockerNode *nodes = arena_alloc_n(a, DockerNode, n + 1);
    for (u32 i = 0; i < n; i++)
        nodes[i] = (DockerNode){&m->entries.items[i]->c, m->entries.items[i]->inspect,
                                str_from_cstr(m->entries.items[i]->pod)};
    DockerTopology t;
    docker_topology_build(a, nodes, n, &t);
    Array(char *) lines = {0};
    for (u32 p = 0; p < t.project_count; p++)
        array_push(&lines, str_cstr(a, str_fmt(a, "box %.*s count=%u", STR_ARG(t.projects[p].title),
                                               t.projects[p].member_count)));
    for (u32 i = 0; i < t.link_count; i++) {
        const DockerLink *l = &t.links[i];
        array_push(&lines, str_cstr(a, str_fmt(a, "link %.*s -> %.*s %s %s",
                                               STR_ARG(nodes[l->from].c->name),
                                               STR_ARG(nodes[l->to].c->name),
                                               docker_kind_name(l->kind), l->label)));
    }
    qsort(lines.items, lines.len, sizeof *lines.items, cmp_lines);
    ByteBuf got = {0};
    for (usize i = 0; i < lines.len; i++) {
        array_append(&got, (const u8 *)lines.items[i], strlen(lines.items[i]));
        array_push(&got, '\n');
    }
    Str expected = read_data(a, "demo.expected");
    CHECK_STR(((Str){(const char *)got.items, got.len}), expected);
    CHECK_EQ(t.project_count, 9);
    CHECK_EQ(n, 34);
    topo_layout_check(a, &t);
    // The backend, as the smoke test finds it.
    DockerEntry *backend = entry_named(e, "shop-backend-1");
    CHECK(backend && str_eq(backend->c.id,
                            S("ce4d7c837896d8ad649e395f36d44faf3c5095450c66852a9bb65a7674b56f11")));
    array_free(&got);
    array_free(&lines);
    arena_free(a);
    docker_engine_free(e);
    fake_stop(&f);
}

// A name the engine gives goes on a command line: one that begins with a dash would be read
// as an option of docker, whatever the quoting.
TEST(docker_names_that_read_as_options_are_refused) {
    CHECK(docker_argument_ok(S("backend")));
    CHECK(docker_argument_ok(S("shop-backend-1")));
    CHECK(docker_argument_ok(S("4f2a9c")));
    CHECK(!docker_argument_ok(S("")));
    CHECK(!docker_argument_ok(S("--privileged")));
    CHECK(!docker_argument_ok(S("-v/:/host")));
    CHECK(!docker_argument_ok(S("a\nb")));
}

// --- Podman ------------------------------------------------------------------------------------

TEST(podman_endpoint_rules) {
    TempTree t;
    tree_new(&t);
    tree_file(&t, "run/podman/podman.sock", "");
    char runtime[600];
    snprintf(runtime, sizeof runtime, "%s/run", t.root);
    DockerLookup l = {.home = t.root, .xdg_runtime_dir = runtime};
    DockerEndpoint ep;

    l.setting = "unix:///from/settings.sock";
    l.container_host = "unix:///from/env.sock";
    l.docker_host = "unix:///docker/is/not/asked.sock";
    CHECK(podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SETTINGS);
    CHECK_STR(str_from_cstr(ep.path), S("/from/settings.sock"));
    CHECK_STR(str_from_cstr(ep.why), S("podman.host in the settings"));

    l.setting = NULL;
    CHECK(podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_ENV);
    CHECK_STR(str_from_cstr(ep.path), S("/from/env.sock"));
    CHECK_STR(str_from_cstr(ep.why), S("CONTAINER_HOST"));

    // Podman's usual remote host is refused, not skipped for a socket.
    l.container_host = "ssh://core@127.0.0.1:52000/run/user/501/podman/podman.sock";
    CHECK(!podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_ENV);
    CHECK(strstr(ep.error, "CONTAINER_HOST") && strstr(ep.error, "ssh://"));

    // The rootless socket under XDG_RUNTIME_DIR; DOCKER_HOST plays no part.
    l.container_host = NULL;
    CHECK(podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SOCKET);
    CHECK(strstr(ep.path, "run/podman/podman.sock") != NULL);
    CHECK(!ep.error[0]);

    // Nothing: no error, the podman program is asked.
    const char *const none[] = {"~/missing.sock", NULL};
    l.sockets = none;
    CHECK(!podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_NONE);
    CHECK(!ep.error[0]);
    CHECK_STR(str_from_cstr(docker_rule_name(DOCKER_RULE_PROGRAM)), S("program"));

    l.setting = "tcp://10.0.0.1:2375";
    CHECK(!podman_endpoint_find(&l, &ep));
    CHECK_EQ(ep.rule, DOCKER_RULE_SETTINGS);
    CHECK(strstr(ep.error, "podman.host") != NULL);
    tree_free(&t);
}

TEST(podman_machine_socket_reads_inspect) {
    char path[128], name[64];
    Str running = S("[{\"Name\": \"old\", \"State\": \"stopped\", \"ConnectionInfo\": "
                    "{\"PodmanSocket\": {\"Path\": \"/tmp/old.sock\"}}},"
                    " {\"Name\": \"podman-machine-default\", \"State\": \"running\", "
                    "\"ConnectionInfo\": {\"PodmanSocket\": {\"Path\": "
                    "\"/var/folders/x/T/podman/podman-machine-default-api.sock\"}}}]");
    CHECK_EQ(podman_machine_socket(running, path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_RUNNING);
    CHECK_STR(str_from_cstr(path), S("/var/folders/x/T/podman/podman-machine-default-api.sock"));
    CHECK_STR(str_from_cstr(name), S("podman-machine-default"));

    Str stopped = S("[{\"Name\": \"dev\", \"State\": \"stopped\", \"ConnectionInfo\": "
                    "{\"PodmanSocket\": {\"Path\": \"/tmp/dev.sock\"}}}]");
    CHECK_EQ(podman_machine_socket(stopped, path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_STOPPED);
    CHECK_STR(str_from_cstr(name), S("dev"));
    CHECK(!path[0]);

    // A socket that is not an absolute path, or holds a control character, or does not fit, is
    // not used.
    const char *bad[] = {
        "[{\"Name\": \"m\", \"State\": \"running\", \"ConnectionInfo\": {\"PodmanSocket\": "
        "{\"Path\": \"relative.sock\"}}}]",
        "[{\"Name\": \"m\", \"State\": \"running\", \"ConnectionInfo\": {\"PodmanSocket\": "
        "{\"Path\": \"/tmp/a\\nb.sock\"}}}]",
        "[{\"Name\": \"m\", \"State\": \"running\", \"ConnectionInfo\": {\"PodmanSocket\": "
        "{\"Path\": \"/a/path/that/is/far/too/long/for/the/buffer/of/this/test/of/the/socket/"
        "and/it/goes/on/and/on/past/one/hundred/and/twenty/eight/bytes/w.sock\"}}}]",
    };
    for (u32 i = 0; i < ARRAY_LEN(bad); i++)
        CHECK_EQ(podman_machine_socket(str_from_cstr(bad[i]), path, sizeof path, name, sizeof name),
                 PODMAN_MACHINE_STOPPED);
    CHECK_EQ(podman_machine_socket(S("[]"), path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_NONE);
    CHECK_EQ(
        podman_machine_socket(S("Error: VM does not exist"), path, sizeof path, name, sizeof name),
        PODMAN_MACHINE_NONE);
    CHECK_EQ(podman_machine_socket(S("{\"Name\": \"m\"}"), path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_NONE);
    CHECK(!path[0] && !name[0]);
    // Items that are not machines are passed over.
    CHECK_EQ(podman_machine_socket(S("[1, \"m\", null]"), path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_NONE);

    // Two that run: the first.
    Str two = S("[{\"Name\": \"a\", \"State\": \"running\", \"ConnectionInfo\": "
                "{\"PodmanSocket\": {\"Path\": \"/tmp/a.sock\"}}},"
                " {\"Name\": \"b\", \"State\": \"running\", \"ConnectionInfo\": "
                "{\"PodmanSocket\": {\"Path\": \"/tmp/b.sock\"}}}]");
    CHECK_EQ(podman_machine_socket(two, path, sizeof path, name, sizeof name),
             PODMAN_MACHINE_RUNNING);
    CHECK_STR(str_from_cstr(path), S("/tmp/a.sock"));
    CHECK_STR(str_from_cstr(name), S("a"));

    // A socket fits when it and its terminator do.
    char small[12], label[3];
    Str fits = S("[{\"Name\": \"m\", \"State\": \"running\", \"ConnectionInfo\": "
                 "{\"PodmanSocket\": {\"Path\": \"/tmp/a.sock\"}}}]");
    CHECK_EQ(podman_machine_socket(fits, small, sizeof small, label, sizeof label),
             PODMAN_MACHINE_RUNNING);
    CHECK_STR(str_from_cstr(small), S("/tmp/a.sock"));
    Str one_more = S("[{\"Name\": \"m\", \"State\": \"running\", \"ConnectionInfo\": "
                     "{\"PodmanSocket\": {\"Path\": \"/tmp/ab.sock\"}}}]");
    CHECK_EQ(podman_machine_socket(one_more, small, sizeof small, label, sizeof label),
             PODMAN_MACHINE_STOPPED);

    // A long name is cut on a character's boundary: "aé" in three bytes is "a".
    Str accented = S("[{\"Name\": \"a\u00e9\", \"State\": \"stopped\"}]");
    CHECK_EQ(podman_machine_socket(accented, small, sizeof small, label, sizeof label),
             PODMAN_MACHINE_STOPPED);
    CHECK_STR(str_from_cstr(label), S("a"));
}

TEST(podman_pods_decode_and_reach_the_entries) {
    Arena *a = arena_new(KB(16));
    DockerPod *pods;
    u32 n;
    Str err = {0};
    Str json = S("[{\"Id\": \"p1\", \"Name\": \"web\", \"InfraId\": \"infra-id\", \"Containers\": "
                 "[{\"Id\": \"infra-id\"}, {\"Id\": \"app-id\"}, {\"Names\": \"no id\"}]},"
                 " {\"Id\": \"p2\", \"Name\": \"empty\"}]");
    CHECK(docker_decode_pods(a, json, &pods, &n, &err));
    CHECK_EQ(n, 2);
    CHECK_STR(pods[0].name, S("web"));
    CHECK_STR(pods[0].infra_id, S("infra-id"));
    CHECK_EQ(pods[0].container_count, 2);
    CHECK_EQ(pods[1].container_count, 0);
    CHECK(!docker_decode_pods(a, S("{}"), &pods, &n, &err));
    CHECK(!docker_decode_pods(a, S("[1]"), &pods, &n, &err));
    CHECK(!docker_decode_pods(a, S("[{"), &pods, &n, &err));
    CHECK(docker_decode_pods(a, json, &pods, &n, &err));

    DockerMachine m = {0};
    DockerContainer list[2] = {mk_container(a, "app", DOCKER_RUNNING, "Up"),
                               mk_container(a, "infra", DOCKER_RUNNING, "Up")};
    docker_machine_merge(&m, list, 1, 1000);
    u64 g = m.generation;
    docker_machine_set_pods(&m, pods, n);
    CHECK(m.generation > g);
    DockerEntry *app = docker_machine_find(&m, S("app-id"));
    CHECK(app && !strcmp(app->pod, "web") && !app->infra);
    // The same pods again: nothing changed.
    g = m.generation;
    docker_machine_set_pods(&m, pods, n);
    CHECK_EQ(m.generation, g);
    // A container that comes after the pods were read gets its pod at once.
    docker_machine_merge(&m, list, 2, 2000);
    DockerEntry *infra = docker_machine_find(&m, S("infra-id"));
    CHECK(infra && !strcmp(infra->pod, "web") && infra->infra);
    // Not counted: it is not shown.
    u32 running = 0, total = 0;
    docker_machine_counts(&m, &running, &total);
    CHECK_EQ(total, 1);
    CHECK_EQ(running, 1);
    // Out of its pod.
    docker_machine_set_pods(&m, pods + 1, 1);
    app = docker_machine_find(&m, S("app-id"));
    CHECK(app && !app->pod[0]);
    docker_machine_free(&m);
    arena_free(a);
}

TEST(podman_pods_are_boxes) {
    Arena *a = arena_new(KB(16));
    DockerContainer c[4] = {mk_container(a, "web-app", DOCKER_RUNNING, "Up"),
                            mk_container(a, "web-cache", DOCKER_RUNNING, "Up"),
                            mk_container(a, "shop-db-1", DOCKER_RUNNING, "Up"),
                            mk_container(a, "lonely", DOCKER_RUNNING, "Up")};
    // A Compose project wins over the pod it was put in; a pod of a project's name is its own box.
    DockerLabel labels[1] = {{S("com.docker.compose.project"), S("web")}};
    c[2].labels = labels;
    c[2].label_count = 1;
    DockerNode nodes[4] = {{&c[0], NULL, S("web")},
                           {&c[1], NULL, S("web")},
                           {&c[2], NULL, S("other")},
                           {&c[3], NULL, S("")}};
    DockerTopology t;
    docker_topology_build(a, nodes, 4, &t);
    CHECK_EQ(t.project_count, 3);
    CHECK_STR(t.projects[0].title, S("pod web"));
    CHECK(t.projects[0].pod && !t.projects[0].standalone);
    CHECK_EQ(t.projects[0].member_count, 2);
    CHECK_STR(t.projects[1].title, S("web"));
    CHECK(!t.projects[1].pod);
    CHECK(t.projects[2].standalone);
    CHECK_EQ(t.project_of[2], 1);
    CHECK_EQ(t.project_of[3], 2);
    arena_free(a);
}

static const char k_pod_scene[] =
    "{\"containers\": ["
    "{\"name\": \"web-infra\", \"image\": \"k8s.gcr.io/pause:3.5\", \"pod\": \"web\","
    " \"infra\": true},"
    "{\"name\": \"web-app\", \"image\": \"nginx:1.27\", \"pod\": \"web\"},"
    "{\"name\": \"lonely\", \"image\": \"busybox\"}"
    "]}";

static bool pods_known(DockerEngine *e, void *arg) {
    UNUSED(arg);
    DockerEntry *app = entry_named(e, "web-app");
    return all_known(e, (void *)(uintptr_t)3) && app && app->pod[0];
}

static bool idle(DockerEngine *e, void *arg) {
    UNUSED(arg);
    return !docker_engine_busy(e);
}

TEST(podman_engine_reads_the_pods) {
    FakeDocker f;
    if (!fake_start(&f, k_pod_scene, "--engine", "podman", NULL)) return;
    DockerEngineOptions o = {.socket = f.socket, .pods = true};
    DockerEngine *e = docker_engine_new(&o, NULL, NULL);
    CHECK(pump(e, 10000, pods_known, NULL));
    CHECK_STR(docker_engine_version(e)->version, S("5.2.0-fake"));
    DockerEntry *infra = entry_named(e, "web-infra");
    CHECK(infra && infra->infra && !strcmp(infra->pod, "web"));
    DockerEntry *lonely = entry_named(e, "lonely");
    CHECK(lonely && !lonely->pod[0]);
    // A list asked again (the events reopened, under load) may still be on its way: it ends.
    CHECK(pump(e, 10000, idle, NULL));
    docker_engine_free(e);
    fake_stop(&f);
}

// Docker has no pods: the error is said once, and the containers are there all the same.
TEST(podman_engine_says_once_when_pods_cannot_be_read) {
    FakeDocker f;
    if (!fake_start(&f, k_pod_scene, NULL)) return;
    DockerEngineOptions o = {.socket = f.socket, .pods = true};
    DockerEngine *e = docker_engine_new(&o, NULL, NULL);
    CHECK(pump(e, 10000, all_known, (void *)(uintptr_t)3));
    docker_engine_refresh(e);
    pump(e, 500, NULL, NULL);
    u32 said = 0;
    DockerNotice notice;
    while (docker_engine_notice(e, &notice))
        if (notice.kind == DOCKER_NOTICE_ERROR && strstr(notice.message, "pods")) said++;
    CHECK_EQ(said, 1);
    docker_engine_free(e);
    fake_stop(&f);
}

// The podman program, a link to the fake named so.
static void podman_link(TempTree *t, char *out, usize cap) {
    snprintf(out, cap, "%s/podman", t->root);
    CHECK(symlink(WYE_FAKE_DOCKER, out) == 0);
    array_push(&t->made, strdup(out));
}

static bool service_settled(PodmanService *s, u32 ms) {
    u64 end = os_now_ns() + (u64)ms * 1000000ull;
    while (os_now_ns() < end) {
        podman_service_poll(s, os_now_ns());
        PodmanServiceState st = podman_service_state(s);
        if (st == PODMAN_READY || st == PODMAN_FAILED) return true;
        os_sleep_ms(5);
    }
    return false;
}

TEST(podman_service_finds_a_running_machine) {
    TempTree t;
    tree_new(&t);
    char program[600];
    podman_link(&t, program, sizeof program);
    setenv("FAKE_PODMAN_MACHINE", "running:podman-machine-default:/tmp/machine-api.sock", 1);
    PodmanService *s = podman_service_new(program, NULL, NULL);
    // Asking sleeps as long as the caller likes: the child's end wakes the loop.
    CHECK_EQ(podman_service_wait_ms(s, 1000), 1000);
    // A poll says when the state changed, and only then.
    bool changed = false;
    u64 end = os_now_ns() + 10000 * 1000000ull;
    while (podman_service_state(s) == PODMAN_ASKING && os_now_ns() < end) {
        changed |= podman_service_poll(s, os_now_ns());
        os_sleep_ms(5);
    }
    CHECK(changed);
    CHECK(!podman_service_poll(s, os_now_ns()));
    CHECK_EQ(podman_service_state(s), PODMAN_READY);
    CHECK_EQ(podman_service_wait_ms(s, 1000), 1000);
    CHECK_STR(str_from_cstr(podman_service_socket(s)), S("/tmp/machine-api.sock"));
    CHECK_STR(str_from_cstr(podman_service_why(s)), S("podman machine podman-machine-default"));
    podman_service_free(s);

    setenv("FAKE_PODMAN_MACHINE", "stopped:dev", 1);
    s = podman_service_new(program, NULL, NULL);
    CHECK(service_settled(s, 10000));
    CHECK_EQ(podman_service_state(s), PODMAN_FAILED);
    CHECK(strstr(podman_service_error(s), "dev") &&
          strstr(podman_service_error(s), "podman machine start"));
    CHECK_STR(str_from_cstr(podman_service_socket(s)), S(""));
    podman_service_free(s);
    unsetenv("FAKE_PODMAN_MACHINE");
    tree_free(&t);
}

static void count_wake(void *user) {
    atomic_fetch_add((_Atomic u32 *)user, 1);
}

TEST(podman_service_finds_podman_on_the_path_and_wakes) {
    TempTree t;
    tree_new(&t);
    char program[600];
    podman_link(&t, program, sizeof program);
    const char *was = getenv("PATH");
    char *path = was ? strdup(was) : NULL;
    setenv("PATH", t.root, 1);
    setenv("FAKE_PODMAN_MACHINE", "running:m:/tmp/m.sock", 1);
    _Atomic u32 wakes = 0;
    PodmanService *s = podman_service_new("", count_wake, (void *)&wakes);
    CHECK(service_settled(s, 10000));
    CHECK_EQ(podman_service_state(s), PODMAN_READY);
    CHECK(atomic_load(&wakes) > 0);
    podman_service_free(s);
    if (path) setenv("PATH", path, 1);
    free(path);
    unsetenv("FAKE_PODMAN_MACHINE");
    tree_free(&t);
}

TEST(podman_service_starts_podman_system_service) {
    TempTree t;
    tree_new(&t);
    char program[600], scene[600], pid_file[600];
    podman_link(&t, program, sizeof program);
    tree_file(&t, "scene.json", k_pod_scene);
    snprintf(scene, sizeof scene, "%s/scene.json", t.root);
    snprintf(pid_file, sizeof pid_file, "%s/service.pid", t.root);
    array_push(&t.made, strdup(pid_file));
    unsetenv("FAKE_PODMAN_MACHINE");
    setenv("FAKE_PODMAN_SCENARIO", scene, 1);
    setenv("FAKE_PODMAN_PID", pid_file, 1);
    PodmanService *s = podman_service_new(program, NULL, NULL);
    u64 end = os_now_ns() + 10000 * 1000000ull;
    while (podman_service_state(s) == PODMAN_ASKING && os_now_ns() < end) {
        podman_service_poll(s, os_now_ns());
        os_sleep_ms(5);
    }
    // The service was started in that poll, too soon to have made its socket: nothing wakes the
    // loop when the file appears, so it looks often.
    CHECK_EQ(podman_service_state(s), PODMAN_STARTING);
    CHECK_EQ(podman_service_wait_ms(s, 1000), 50);
    CHECK_EQ(podman_service_wait_ms(s, 10), 10);
    CHECK(service_settled(s, 10000));
    CHECK_EQ(podman_service_state(s), PODMAN_READY);
    CHECK_STR(str_from_cstr(podman_service_why(s)), S("podman system service, run by Wye"));
    char socket[256];
    snprintf(socket, sizeof socket, "%s", podman_service_socket(s));
    CHECK(strncmp(socket, "/tmp/wye-podman-", 16) == 0);
    // The engine talks to the service it started.
    DockerEngineOptions o = {.socket = socket, .pods = true};
    DockerEngine *e = docker_engine_new(&o, NULL, NULL);
    CHECK(pump(e, 10000, pods_known, NULL));
    docker_engine_free(e);
    // The service and its folder go with it.
    podman_service_free(s);
    CHECK(!os_file_info(socket).exists);
    *strrchr(socket, '/') = 0;
    CHECK(!os_file_info(socket).exists);
    FILE *f = fopen(pid_file, "r");
    int pid = 0;
    CHECK(f && fscanf(f, "%d", &pid) == 1 && pid > 0);
    if (f) fclose(f);
    CHECK(pid > 0 && kill(pid, 0) != 0);
    unsetenv("FAKE_PODMAN_SCENARIO");
    unsetenv("FAKE_PODMAN_PID");
    tree_free(&t);
}

TEST(podman_service_says_why_it_failed) {
    // No such program.
    PodmanService *s = podman_service_new("/nonexistent/podman", NULL, NULL);
    CHECK(service_settled(s, 5000));
    CHECK_EQ(podman_service_state(s), PODMAN_FAILED);
    CHECK(strstr(podman_service_error(s), "\"podman\": {\"program\"") != NULL);
    podman_service_free(s);
    // The service ends at once: what it said on stderr.
    TempTree t;
    tree_new(&t);
    char program[600];
    podman_link(&t, program, sizeof program);
    unsetenv("FAKE_PODMAN_MACHINE");
    unsetenv("FAKE_PODMAN_SCENARIO");
    s = podman_service_new(program, NULL, NULL);
    CHECK(service_settled(s, 10000));
    CHECK_EQ(podman_service_state(s), PODMAN_FAILED);
    CHECK_STR(str_from_cstr(podman_service_error(s)),
              S("podman system service ended: Error: fake podman: system service needs "
                "unix://PATH and FAKE_PODMAN_SCENARIO"));
    podman_service_free(s);
    tree_free(&t);
    // It ends saying nothing: no colon and nothing after it.
    tree_new(&t);
    podman_link(&t, program, sizeof program);
    setenv("FAKE_PODMAN_SCENARIO", "", 1);
    s = podman_service_new(program, NULL, NULL);
    CHECK(service_settled(s, 10000));
    CHECK_STR(str_from_cstr(podman_service_error(s)), S("podman system service ended"));
    podman_service_free(s);
    unsetenv("FAKE_PODMAN_SCENARIO");
    tree_free(&t);
}
