// `make docker`: the Containers engine against the real Docker daemon. The Makefile brings up
// the Compose project of tests/docker/compose.yml as wye-docker-check, runs this, and takes it
// down.
//
//   docker_check PROJECT
//
// Finds the endpoint as the editor does, opens an engine on it, waits for the project's six
// containers, checks the links the topology finds between them and that every running one gets
// CPU and memory from its stats. Exits 0 when everything was seen, 1 otherwise, and says why.
#include "docker/endpoint.h"
#include "docker/engine.h"
#include "docker/topology.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void wake(void *user) {
    UNUSED(user);
}

static const char *const k_links[] = {
    "api -> postgres database postgres", "api -> redis cache redis",
    "api -> rabbitmq broker broker",     "worker -> postgres database postgres",
    "worker -> rabbitmq broker broker",  "nginx -> api other api",
};

static bool in_project(const DockerEntry *e, const char *project) {
    Str p;
    return docker_label(&e->c, "com.docker.compose.project", &p) &&
           str_eq(p, str_from_cstr(project));
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: docker_check PROJECT\n");
        return 2;
    }
    const char *project = argv[1];
    DockerLookup lookup;
    docker_lookup_from_env(&lookup, NULL);
    DockerEndpoint ep;
    if (!docker_endpoint_find(&lookup, &ep)) {
        fprintf(stderr, "docker_check: no endpoint: %s\n", ep.error);
        return 1;
    }
    printf("endpoint %s (%s)\n", ep.path, ep.why);
    DockerEngineOptions o = {.socket = ep.path, .stats = true, .stats_interval_ms = 1000};
    DockerEngine *e = docker_engine_new(&o, wake, NULL);
    Arena *arena = arena_new(KB(64));
    bool links_ok = false, stats_ok = false;
    u64 start = os_now_ns();
    char missing[256] = "";
    while (os_now_ns() - start < 90ull * 1000000000ull && !(links_ok && stats_ok)) {
        docker_engine_poll(e, os_now_ns());
        os_sleep_ms(20);
        if (docker_engine_state(e) == DOCKER_TOO_OLD) {
            fprintf(stderr, "docker_check: %s\n", docker_engine_error(e));
            break;
        }
        DockerMachine *m = docker_engine_machine(e);
        DockerEntry *mine[16];
        u32 n = 0;
        for (usize i = 0; i < m->entries.len && n < 16; i++)
            if (in_project(m->entries.items[i], project)) mine[n++] = m->entries.items[i];
        if (n < 6) continue;
        Str ids[16];
        for (u32 i = 0; i < n; i++) ids[i] = mine[i]->c.id;
        docker_engine_set_visible(e, ids, n);
        // Links need every inspect (the environment).
        bool inspected = true;
        for (u32 i = 0; i < n; i++) inspected &= mine[i]->inspect != NULL;
        if (!inspected) continue;
        arena_clear(arena);
        DockerNode nodes[16];
        for (u32 i = 0; i < n; i++) nodes[i] = (DockerNode){&mine[i]->c, mine[i]->inspect, S("")};
        DockerTopology t;
        docker_topology_build(arena, nodes, n, &t);
        links_ok = true;
        for (usize k = 0; k < ARRAY_LEN(k_links); k++) {
            bool found = false;
            for (u32 l = 0; l < t.link_count && !found; l++) {
                char line[256];
                snprintf(line, sizeof line, "%.*s -> %.*s %s %s",
                         STR_ARG(t.service[t.links[l].from]), STR_ARG(t.service[t.links[l].to]),
                         docker_kind_name(t.links[l].kind), t.links[l].label);
                found = !strcmp(line, k_links[k]);
            }
            if (!found) {
                links_ok = false;
                snprintf(missing, sizeof missing, "link %s", k_links[k]);
            }
        }
        stats_ok = true;
        for (u32 i = 0; i < n; i++) {
            if (mine[i]->c.state != DOCKER_RUNNING) continue;
            if (mine[i]->cpu < 0 || mine[i]->memory == 0) {
                stats_ok = false;
                snprintf(missing, sizeof missing, "stats of %.*s", STR_ARG(mine[i]->c.name));
            }
        }
    }
    DockerMachine *m = docker_engine_machine(e);
    for (usize i = 0; i < m->entries.len; i++) {
        const DockerEntry *d = m->entries.items[i];
        if (!in_project(d, project)) continue;
        printf("container %.*s %s cpu=%.2f%% memory=%lluMB\n", STR_ARG(d->c.name),
               docker_state_name(d->c.state), d->cpu,
               (unsigned long long)(d->memory / (1024 * 1024)));
    }
    docker_engine_free(e);
    arena_free(arena);
    if (!links_ok || !stats_ok) {
        fprintf(stderr, "docker_check: not seen within 90 s: %s\n",
                missing[0] ? missing : "the containers");
        return 1;
    }
    printf("docker_check: ok, %zu links and the stats of every running container\n",
           ARRAY_LEN(k_links));
    return 0;
}
