// Everything the Docker daemon or Podman can send, and the geometry built from it.
//  - every decoder on raw bytes and on JSON assembled from the keys Docker uses: never a crash,
//    every string it returns bounded and free of control characters;
//  - Podman's pods and what `podman machine inspect` prints: a socket only when it is an
//    absolute path that fits, free of control characters;
//  - the machine fed lists, inspects, stats and events in any order stays consistent;
//  - the topology over decoded containers: links between known containers, never to itself,
//    every container in exactly one project;
//  - the layout over sizes, links and pins read from the bytes: refused or laid out with its
//    invariants (cards inside their boxes, no overlap except between two pins, routes that start
//    and end on their cards, axis-aligned segments).
#include "base/arena.h"
#include "base/array.h"
#include "docker/layout.h"
#include "docker/model.h"
#include "docker/podman.h"
#include "docker/topology.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static u32 next_u16(Bytes *b) {
    return (u32)next(b) | (u32)next(b) << 8;
}

static void clean_text(Str s, usize max) {
    ASSERT(s.len <= max);
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        ASSERT(c >= 0x20 && c != 0x7f);
    }
}

static void check_container(const DockerContainer *c) {
    clean_text(c->id, DOCKER_MAX_TEXT);
    clean_text(c->name, DOCKER_MAX_TEXT);
    clean_text(c->image, DOCKER_MAX_TEXT);
    clean_text(c->status, DOCKER_MAX_TEXT);
    ASSERT(c->label_count <= DOCKER_MAX_LABELS && c->port_count <= DOCKER_MAX_PORTS);
    ASSERT(c->network_count <= DOCKER_MAX_NETWORKS && c->mount_count <= DOCKER_MAX_MOUNTS);
    ASSERT((u32)c->state < DOCKER_STATE_COUNT);
    for (u32 i = 0; i < c->label_count; i++) {
        clean_text(c->labels[i].key, DOCKER_MAX_TEXT);
        clean_text(c->labels[i].value, DOCKER_MAX_TEXT);
    }
    for (u32 i = 0; i < c->network_count; i++) {
        ASSERT(c->networks[i].alias_count <= DOCKER_MAX_ALIASES);
        clean_text(c->networks[i].name, DOCKER_MAX_TEXT);
    }
}

// --- JSON from the bytes ------------------------------------------------------------------------

static const char *const k_keys[] = {
    "Id",
    "Names",
    "Name",
    "InfraId",
    "Containers",
    "ConnectionInfo",
    "PodmanSocket",
    "Path",
    "Image",
    "ImageID",
    "Command",
    "Created",
    "State",
    "Status",
    "Labels",
    "Ports",
    "PrivatePort",
    "PublicPort",
    "IP",
    "Type",
    "NetworkSettings",
    "Networks",
    "IPAddress",
    "Aliases",
    "Mounts",
    "Source",
    "Destination",
    "RW",
    "Config",
    "Env",
    "Healthcheck",
    "Test",
    "Health",
    "Log",
    "Output",
    "HostConfig",
    "Memory",
    "NanoCpus",
    "RestartPolicy",
    "Name",
    "Path",
    "Args",
    "StartedAt",
    "ExitCode",
    "Tty",
    "cpu_stats",
    "cpu_usage",
    "total_usage",
    "percpu_usage",
    "system_cpu_usage",
    "online_cpus",
    "memory_stats",
    "usage",
    "limit",
    "stats",
    "inactive_file",
    "total_inactive_file",
    "Action",
    "status",
    "id",
    "Actor",
    "ID",
    "Attributes",
    "name",
    "time",
    "timeNano",
    "ApiVersion",
    "Version",
    "Os",
    "Arch",
    "message",
    "com.docker.compose.project",
    "com.docker.compose.service",
    "com.docker.compose.depends_on",
};

static const char *const k_strings[] = {
    "",           "running",
    "exited",     "restarting",
    "postgres",   "postgres:16",
    "redis:7",    "/web",
    "1.41",       "1.40",
    "x.y",        "start",
    "die",        "health_status: healthy",
    "container",  "a\001b",
    "\x1b[31m",   "NAME=v",
    "=x",         "A",
    "shop",       "api:service_started:false",
    "\xc2\x85",   "CMD-SHELL",
    "NONE",       "é",
    "traefik:v3", "shop_default",
};

static void put(ByteBuf *o, const char *s) {
    array_append(o, (const u8 *)s, strlen(s));
}

static void put_string(ByteBuf *o, const char *s) {
    array_push(o, '"');
    for (const char *p = s; *p; p++) {
        u8 c = (u8)*p;
        if (c < 0x20 || c == '"' || c == '\\') {
            char esc[8];
            snprintf(esc, sizeof esc, "\\u%04x", c);
            put(o, esc);
        } else {
            array_push(o, c);
        }
    }
    array_push(o, '"');
}

static void gen_value(Bytes *b, ByteBuf *o, int depth) {
    u8 k = next(b);
    if (depth > 6) k %= 4;
    switch (k % 8) {
    case 0:
        put_string(o, k_strings[next(b) % ARRAY_LEN(k_strings)]);
        break;
    case 1: {
        char num[32];
        u8 m = next(b);
        if (m % 4 == 0)
            snprintf(num, sizeof num, "%u", next_u16(b));
        else if (m % 4 == 1)
            snprintf(num, sizeof num, "-%u", next_u16(b));
        else if (m % 4 == 2)
            snprintf(num, sizeof num, "1e%u", next(b) % 40);
        else
            snprintf(num, sizeof num, "%u.%u", next_u16(b), next(b));
        put(o, num);
        break;
    }
    case 2:
        put(o, next(b) & 1 ? "true" : "null");
        break;
    case 3: {
        // A long string, for the bounds.
        array_push(o, '"');
        u32 n = next_u16(b) % 12000;
        for (u32 i = 0; i < n; i++) array_push(o, (u8)('a' + i % 26));
        array_push(o, '"');
        break;
    }
    case 4:
    case 5: {
        array_push(o, '[');
        u32 n = next(b) % 6;
        for (u32 i = 0; i < n; i++) {
            if (i) array_push(o, ',');
            gen_value(b, o, depth + 1);
        }
        array_push(o, ']');
        break;
    }
    default: {
        array_push(o, '{');
        u32 n = next(b) % 7;
        for (u32 i = 0; i < n; i++) {
            if (i) array_push(o, ',');
            put_string(o, k_keys[next(b) % ARRAY_LEN(k_keys)]);
            array_push(o, ':');
            gen_value(b, o, depth + 1);
        }
        array_push(o, '}');
        break;
    }
    }
}

static void decode_podman(Arena *a, Str json) {
    DockerPod *pods;
    u32 n;
    if (docker_decode_pods(a, json, &pods, &n, NULL)) {
        ASSERT(n <= DOCKER_MAX_PODS);
        for (u32 i = 0; i < n; i++) {
            clean_text(pods[i].name, DOCKER_POD_NAME - 1);
            ASSERT(pods[i].container_count <= DOCKER_MAX_CONTAINERS);
            for (u32 k = 0; k < pods[i].container_count; k++)
                clean_text(pods[i].containers[k], DOCKER_MAX_TEXT);
        }
        // Onto a machine of containers whose ids are the pods' own.
        DockerMachine m = {0};
        DockerContainer cs[4] = {0};
        u32 count = 0;
        for (u32 i = 0; i < n && count < 4; i++)
            for (u32 k = 0; k < pods[i].container_count && count < 4; k++)
                cs[count++] = (DockerContainer){.id = pods[i].containers[k], .name = S("c")};
        docker_machine_merge(&m, cs, count, 1);
        docker_machine_set_pods(&m, pods, n);
        for (usize i = 0; i < m.entries.len; i++)
            clean_text(str_from_cstr(m.entries.items[i]->pod), DOCKER_POD_NAME - 1);
        docker_machine_free(&m);
    }
    char path[128], name[64];
    PodmanMachine found = podman_machine_socket(json, path, sizeof path, name, sizeof name);
    clean_text(str_from_cstr(name), sizeof name - 1);
    ASSERT(found == PODMAN_MACHINE_RUNNING ? path[0] == '/' : !path[0]);
    clean_text(str_from_cstr(path), sizeof path - 1);
}

static void decode_all(Arena *a, Str json, u8 which) {
    switch (which % 7) {
    case 0: {
        DockerContainer *list;
        u32 n;
        if (docker_decode_list(a, json, &list, &n, NULL)) {
            ASSERT(n <= DOCKER_MAX_CONTAINERS);
            for (u32 i = 0; i < n; i++) check_container(&list[i]);
        }
        break;
    }
    case 1: {
        DockerInspect in;
        if (docker_decode_inspect(a, json, &in, NULL)) {
            ASSERT(in.env_count <= DOCKER_MAX_ENV);
            for (u32 i = 0; i < in.env_count; i++) {
                clean_text(in.env[i].name, DOCKER_MAX_TEXT);
                clean_text(in.env[i].value, DOCKER_MAX_VALUE);
            }
            clean_text(in.command, DOCKER_MAX_VALUE);
            clean_text(in.health_log, DOCKER_MAX_TEXT);
        }
        break;
    }
    case 2: {
        DockerStats s, prev = {0};
        if (docker_decode_stats(a, json, &s, NULL)) {
            ASSERT(s.online_cpus >= 1);
            f64 cpu = docker_cpu_percent(&prev, &s);
            ASSERT(!isnan(cpu));
            (void)docker_memory_bytes(&s);
        }
        break;
    }
    case 3: {
        DockerEvent e;
        if (docker_decode_event(a, json, &e, NULL)) {
            clean_text(e.action, DOCKER_MAX_TEXT);
            clean_text(e.id, DOCKER_MAX_TEXT);
        }
        break;
    }
    case 4: {
        DockerVersion v;
        if (docker_decode_version(a, json, &v, NULL)) (void)docker_api_supported(&v);
        break;
    }
    case 5:
        decode_podman(a, json);
        break;
    default:
        clean_text(docker_error_message(a, json), DOCKER_MAX_TEXT);
        break;
    }
}

// --- the topology over containers described by the bytes ----------------------------------------

static const char *const k_projects[] = {"", "shop", "edge", "blog"};
static const char *const k_services[] = {"backend", "postgres", "redis", "rabbitmq",
                                         "proxy",   "web",      "worker"};
static const char *const k_images[] = {
    "postgres:16",   "redis:7", "rabbitmq:3", "traefik:v3", "nginxproxy/nginx-proxy",
    "ghcr.io/a/b:1", "busybox"};
static const char *const k_nets[] = {"shop_default", "edge", "blog_default"};
static const char *const k_values[] = {"postgres://u:p@postgres:5432/db",
                                       "redis://redis",
                                       "postgres_backup",
                                       "amqp://rabbitmq",
                                       "http://web:80",
                                       "shop-backend-1",
                                       "x.example.com"};

static void topology_scene(Arena *a, Bytes *b) {
    u32 n = next(b) % 24;
    DockerContainer *c = arena_alloc_n(a, DockerContainer, n + 1);
    DockerInspect *in = arena_alloc_n(a, DockerInspect, n + 1);
    DockerNode *nodes = arena_alloc_n(a, DockerNode, n + 1);
    for (u32 i = 0; i < n; i++) {
        Str project = str_from_cstr(k_projects[next(b) % ARRAY_LEN(k_projects)]);
        Str service = str_from_cstr(k_services[next(b) % ARRAY_LEN(k_services)]);
        c[i].id = str_fmt(a, "%064u", i);
        c[i].name = str_fmt(a, "%.*s-%.*s-%u", STR_ARG(project), STR_ARG(service), next(b) % 3);
        c[i].image = str_from_cstr(k_images[next(b) % ARRAY_LEN(k_images)]);
        c[i].labels = arena_alloc_n(a, DockerLabel, 6);
        if (project.len) {
            c[i].labels[c[i].label_count++] =
                (DockerLabel){S("com.docker.compose.project"), project};
            c[i].labels[c[i].label_count++] =
                (DockerLabel){S("com.docker.compose.service"), service};
            c[i].labels[c[i].label_count++] =
                (DockerLabel){S("com.docker.compose.project.config_files"),
                              next(b) & 1 ? S("/x/docker-compose.prod.yml") : S("compose.yml")};
        }
        u8 extra = next(b);
        if (extra & 1)
            c[i].labels[c[i].label_count++] =
                (DockerLabel){S("com.docker.compose.depends_on"),
                              str_fmt(a, "%s:service_started:false",
                                      k_services[next(b) % ARRAY_LEN(k_services)])};
        if (extra & 2)
            c[i].labels[c[i].label_count++] = (DockerLabel){S("traefik.enable"), S("true")};
        if (extra & 4)
            c[i].labels[c[i].label_count++] = (DockerLabel){
                S("wye.links"), str_from_cstr(k_services[next(b) % ARRAY_LEN(k_services)])};
        c[i].network_count = next(b) % 3;
        c[i].networks = arena_alloc_n(a, DockerNetwork, 3);
        for (u32 k = 0; k < c[i].network_count; k++) {
            c[i].networks[k].name = str_from_cstr(k_nets[next(b) % ARRAY_LEN(k_nets)]);
            if (next(b) & 1) c[i].networks[k].aliases[c[i].networks[k].alias_count++] = S("db");
        }
        in[i].id = c[i].id;
        in[i].env_count = next(b) % 4;
        in[i].env = arena_alloc_n(a, DockerEnv, 4);
        for (u32 k = 0; k < in[i].env_count; k++)
            in[i].env[k] = (DockerEnv){next(b) & 1 ? S("VIRTUAL_HOST") : S("URL"),
                                       str_from_cstr(k_values[next(b) % ARRAY_LEN(k_values)])};
        nodes[i] = (DockerNode){&c[i], next(b) % 4 ? &in[i] : NULL, next(b) % 3 ? S("") : S("pod")};
    }
    DockerTopology t;
    docker_topology_build(a, nodes, n, &t);
    u32 members = 0;
    for (u32 p = 0; p < t.project_count; p++) {
        members += t.projects[p].member_count;
        for (u32 k = 0; k < t.projects[p].member_count; k++) {
            ASSERT(t.projects[p].members[k] < n);
            ASSERT(t.project_of[t.projects[p].members[k]] == p);
        }
    }
    ASSERT(members == n);
    for (u32 i = 0; i < t.link_count; i++) {
        ASSERT(t.links[i].from < n && t.links[i].to < n && t.links[i].from != t.links[i].to);
        ASSERT(i == 0 || t.links[i - 1].from < t.links[i].from ||
               (t.links[i - 1].from == t.links[i].from && t.links[i - 1].to < t.links[i].to));
    }
}

// --- the machine --------------------------------------------------------------------------------

static void machine_ops(Arena *a, Bytes *b) {
    DockerMachine m = {0};
    u64 now = 1000000000ull;
    u32 ops = next(b) % 40;
    for (u32 i = 0; i < ops; i++) {
        now += (u64)next_u16(b) * 1000000ull;
        u8 op = next(b);
        u32 n = next(b) % 6;
        DockerContainer list[6];
        memset(list, 0, sizeof list);
        for (u32 k = 0; k < n; k++) {
            u8 x = next(b);
            list[k].id = str_fmt(a, "id%u", x % 8);
            list[k].name = str_fmt(a, "c%u", x % 5);
            list[k].state = (DockerState)(next(b) % DOCKER_STATE_COUNT);
            list[k].status = next(b) & 1 ? S("Up") : S("Exited");
        }
        Str id = str_fmt(a, "id%u", next(b) % 8);
        switch (op % 4) {
        case 0:
            docker_machine_merge(&m, list, n, now);
            break;
        case 1: {
            DockerEnv env = {S("A"), str_fmt(a, "%u", next(b))};
            DockerInspect in = {.id = id, .env = &env, .env_count = 1};
            docker_machine_set_inspect(&m, &in);
            break;
        }
        case 2: {
            DockerStats s = {.cpu_total = (u64)next_u16(b) << 20,
                             .system = (u64)next_u16(b) << 24,
                             .online_cpus = next(b) % 4 + 1,
                             .memory_usage = next_u16(b),
                             .memory_inactive = next_u16(b),
                             .valid = next(b) % 4 != 0};
            docker_machine_add_stats(&m, id, &s, now);
            break;
        }
        default: {
            DockerEvent e = {.kind = (DockerEventKind)(next(b) % 12),
                             .action = S("die"),
                             .id = id,
                             .time = next(b)};
            docker_machine_event(&m, &e, now);
            break;
        }
        }
        for (usize k = 0; k < m.entries.len; k++) {
            const DockerEntry *e = m.entries.items[k];
            ASSERT(e->ring_count <= DOCKER_STATS_RING && e->event_count <= DOCKER_EVENT_LOG);
            if (k) ASSERT(str_cmp(m.entries.items[k - 1]->c.name, e->c.name) <= 0);
        }
    }
    u32 running, total;
    docker_machine_counts(&m, &running, &total);
    ASSERT(running <= total);
    docker_machine_free(&m);
}

// --- the layout ---------------------------------------------------------------------------------

static bool overlap(LayoutRect a, LayoutRect b) {
    const f32 eps = 0.01f;
    return a.x < b.x + b.w - eps && b.x < a.x + a.w - eps && a.y < b.y + b.h - eps &&
           b.y < a.y + a.h - eps;
}

static bool on_border(LayoutPoint p, LayoutRect r) {
    const f32 eps = 0.01f;
    bool in_x = p.x >= r.x - eps && p.x <= r.x + r.w + eps;
    bool in_y = p.y >= r.y - eps && p.y <= r.y + r.h + eps;
    bool on_v = fabsf(p.x - r.x) < eps || fabsf(p.x - (r.x + r.w)) < eps;
    bool on_h = fabsf(p.y - r.y) < eps || fabsf(p.y - (r.y + r.h)) < eps;
    return (on_v && in_y) || (on_h && in_x);
}

static bool pinned(const LayoutCard *c) {
    return c->fixed && isfinite(c->x) && isfinite(c->y);
}

static void layout_bytes(Arena *a, Bytes *b) {
    u32 boxes = next(b) % 9;
    u32 cards = next(b) % 48;
    u32 edges = next(b) % 96;
    LayoutCard *c = arena_alloc_n(a, LayoutCard, cards + 1);
    LayoutEdge *e = arena_alloc_n(a, LayoutEdge, edges + 1);
    static const f32 k_special[] = {0, -50, 1e30f, 300, 12.5f, 248};
    for (u32 i = 0; i < cards; i++) {
        u8 flags = next(b);
        // Now and then a box out of range, which must be refused.
        c[i].box = flags == 255 ? boxes : (boxes ? next(b) % boxes : 0);
        c[i].fixed = flags & 1;
        if (flags & 2) {
            c[i].x = k_special[next(b) % ARRAY_LEN(k_special)];
            c[i].y = flags & 4 ? NAN : (f32)next_u16(b) / 8.0f;
        } else {
            c[i].x = (f32)next_u16(b) / 16.0f;
            c[i].y = (f32)next_u16(b) / 16.0f;
        }
    }
    for (u32 i = 0; i < edges; i++) {
        u32 limit = next(b) == 255 ? cards + 1 : (cards ? cards : 1);
        e[i] = (LayoutEdge){next(b) % limit, next(b) % limit};
    }
    LayoutInput in = {.cards = c,
                      .card_count = cards,
                      .edges = e,
                      .edge_count = edges,
                      .box_count = boxes,
                      .aspect = (f32)(next(b) % 5) * 0.5f};
    LayoutResult r;
    if (!layout_compute(a, &in, &r)) return;
    for (u32 i = 0; i < cards; i++) {
        LayoutRect k = r.cards[i], x = r.boxes[c[i].box];
        ASSERT(k.x >= x.x + LAYOUT_PAD - 0.01f && k.x + k.w <= x.x + x.w - LAYOUT_PAD + 0.01f);
        ASSERT(k.y >= x.y + LAYOUT_TITLE + LAYOUT_PAD - 0.01f &&
               k.y + k.h <= x.y + x.h - LAYOUT_PAD + 0.01f);
        for (u32 j = i + 1; j < cards; j++)
            if (!(pinned(&c[i]) && pinned(&c[j]))) ASSERT(!overlap(k, r.cards[j]));
    }
    for (u32 i = 0; i < boxes; i++)
        for (u32 j = i + 1; j < boxes; j++)
            if (r.boxes[i].w > 0 && r.boxes[j].w > 0) ASSERT(!overlap(r.boxes[i], r.boxes[j]));
    for (u32 i = 0; i < edges; i++) {
        LayoutRoute route = r.routes[i];
        if (e[i].from == e[i].to) {
            ASSERT(route.count == 0);
            continue;
        }
        ASSERT(route.count >= 2 && route.first + route.count <= r.point_count);
        const LayoutPoint *p = r.points + route.first;
        ASSERT(on_border(p[0], r.cards[e[i].from]));
        ASSERT(on_border(p[route.count - 1], r.cards[e[i].to]));
        for (u32 k = 0; k + 1 < route.count; k++)
            ASSERT(p[k].x == p[k + 1].x || p[k].y == p[k + 1].y);
        ASSERT(layout_label_segment(&r, i) >= 0);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size == 0) return 0;
    Arena *a = arena_new(KB(64));
    Bytes b = {data + 1, size - 1, 0};
    u8 mode = data[0];
    switch (mode % 10) {
    case 0:
    case 1:
    case 2:
    case 3:
    case 4:
    case 5:
        decode_all(a, (Str){(const char *)data + 1, size - 1}, mode);
        break;
    case 6: {
        // Assembled JSON reaches the decoders' fields, raw bytes rarely do.
        ByteBuf json = {0};
        u8 which = next(&b);
        gen_value(&b, &json, 0);
        if (which & 0x40) {
            // A list of assembled containers, then the topology over them.
            ByteBuf list = {0};
            array_push(&list, '[');
            array_append(&list, json.items, json.len);
            array_push(&list, ']');
            DockerContainer *cs;
            u32 n;
            if (docker_decode_list(a, (Str){(const char *)list.items, list.len}, &cs, &n, NULL)) {
                DockerNode *nodes = arena_alloc_n(a, DockerNode, n + 1);
                for (u32 i = 0; i < n; i++) nodes[i] = (DockerNode){&cs[i], NULL, S("")};
                DockerTopology t;
                docker_topology_build(a, nodes, n, &t);
            }
            array_free(&list);
        } else {
            decode_all(a, (Str){(const char *)json.items, json.len}, which);
        }
        array_free(&json);
        break;
    }
    case 7:
        topology_scene(a, &b);
        break;
    case 8:
        machine_ops(a, &b);
        break;
    default:
        layout_bytes(a, &b);
        break;
    }
    arena_free(a);
    return 0;
}
