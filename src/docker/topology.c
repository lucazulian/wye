#include "docker/topology.h"

#include <stdlib.h>
#include <string.h>

// More links than this are dropped: a graph with so many lines says nothing more.
#define TOPOLOGY_MAX_LINKS 32768

static const struct {
    const char *image;
    DockerKind kind;
} k_service_kinds[] = {
    {"postgres", DOCKER_KIND_DATABASE},
    {"postgis", DOCKER_KIND_DATABASE},
    {"postgresql", DOCKER_KIND_DATABASE},
    {"timescaledb", DOCKER_KIND_DATABASE},
    {"mysql", DOCKER_KIND_DATABASE},
    {"mariadb", DOCKER_KIND_DATABASE},
    {"mongo", DOCKER_KIND_DATABASE},
    {"mongodb", DOCKER_KIND_DATABASE},
    {"clickhouse-server", DOCKER_KIND_DATABASE},
    {"cockroach", DOCKER_KIND_DATABASE},
    {"mssql-server", DOCKER_KIND_DATABASE},
    {"couchdb", DOCKER_KIND_DATABASE},
    {"cassandra", DOCKER_KIND_DATABASE},
    {"neo4j", DOCKER_KIND_DATABASE},
    {"elasticsearch", DOCKER_KIND_DATABASE},
    {"opensearch", DOCKER_KIND_DATABASE},
    {"redis", DOCKER_KIND_CACHE},
    {"valkey", DOCKER_KIND_CACHE},
    {"keydb", DOCKER_KIND_CACHE},
    {"dragonfly", DOCKER_KIND_CACHE},
    {"memcached", DOCKER_KIND_CACHE},
    {"rabbitmq", DOCKER_KIND_BROKER},
    {"kafka", DOCKER_KIND_BROKER},
    {"cp-kafka", DOCKER_KIND_BROKER},
    {"redpanda", DOCKER_KIND_BROKER},
    {"nats", DOCKER_KIND_BROKER},
    {"mosquitto", DOCKER_KIND_BROKER},
    {"activemq", DOCKER_KIND_BROKER},
    {"emqx", DOCKER_KIND_BROKER},
    {"nginx", DOCKER_KIND_PROXY},
    {"nginx-proxy", DOCKER_KIND_PROXY},
    {"traefik", DOCKER_KIND_PROXY},
    {"caddy", DOCKER_KIND_PROXY},
    {"haproxy", DOCKER_KIND_PROXY},
    {"envoy", DOCKER_KIND_PROXY},
};

static const char *const k_kind_names[DOCKER_KIND_COUNT] = {
    [DOCKER_KIND_OTHER] = "other", [DOCKER_KIND_DATABASE] = "database",
    [DOCKER_KIND_CACHE] = "cache", [DOCKER_KIND_BROKER] = "broker",
    [DOCKER_KIND_PROXY] = "proxy",
};

const char *docker_kind_name(DockerKind kind) {
    return (u32)kind < DOCKER_KIND_COUNT ? k_kind_names[kind] : "other";
}

Str docker_image_base(Str image) {
    usize at = str_find_char(image, '@');
    if (at != STR_NPOS) image = str_sub(image, 0, at);
    for (usize i = image.len; i > 0; i--) {
        if (image.ptr[i - 1] == '/') {
            image = str_sub(image, i, image.len);
            break;
        }
    }
    usize colon = str_find_char(image, ':');
    if (colon != STR_NPOS) image = str_sub(image, 0, colon);
    return image;
}

static bool eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++) {
        char x = a.ptr[i], y = b.ptr[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

DockerKind docker_image_kind(Str image) {
    Str base = docker_image_base(image);
    for (usize i = 0; i < ARRAY_LEN(k_service_kinds); i++)
        if (eq_nocase(base, str_from_cstr(k_service_kinds[i].image)))
            return k_service_kinds[i].kind;
    return DOCKER_KIND_OTHER;
}

static bool contains_nocase(Str hay, const char *needle) {
    usize n = strlen(needle);
    for (usize i = 0; i + n <= hay.len; i++)
        if (eq_nocase(str_sub(hay, i, i + n), (Str){needle, n})) return true;
    return false;
}

static bool contains_any(Str s, const char *const *words) {
    for (usize i = 0; words[i]; i++)
        if (contains_nocase(s, words[i])) return true;
    return false;
}

DockerIcon docker_icon(DockerKind kind, Str service, Str image) {
    static const char *const k_worker[] = {"worker", "queue", "job", "cron", "scheduler", NULL};
    static const char *const k_key[] = {"auth",  "keycloak", "vault", "identity",
                                        "oauth", "sso",      NULL};
    static const char *const k_server[] = {"api", "backend", "server", "app", "web", NULL};
    switch (kind) {
    case DOCKER_KIND_DATABASE:
        return DOCKER_ICON_DATABASE;
    case DOCKER_KIND_CACHE:
        return DOCKER_ICON_CACHE;
    case DOCKER_KIND_BROKER:
        return DOCKER_ICON_BROKER;
    case DOCKER_KIND_PROXY:
        return DOCKER_ICON_PROXY;
    default:
        break;
    }
    Str base = docker_image_base(image);
    if (contains_any(service, k_worker)) return DOCKER_ICON_WORKER;
    if (contains_any(service, k_key) || contains_any(base, k_key)) return DOCKER_ICON_KEY;
    if (contains_any(service, k_server)) return DOCKER_ICON_SERVER;
    return DOCKER_ICON_CONTAINER;
}

static bool host_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
           c == '_' || c == '-';
}

bool docker_names_host(Str text, Str host) {
    if (host.len == 0 || host.len > text.len) return false;
    for (usize i = 0; i + host.len <= text.len; i++) {
        if (i > 0 && host_char(text.ptr[i - 1])) continue;
        if (!eq_nocase(str_sub(text, i, i + host.len), host)) continue;
        usize end = i + host.len;
        if (end < text.len && host_char(text.ptr[end])) continue;
        return true;
    }
    return false;
}

static Str base_name(Str path) {
    for (usize i = path.len; i > 0; i--)
        if (path.ptr[i - 1] == '/') return str_sub(path, i, path.len);
    return path;
}

Str docker_compose_env(Arena *arena, Str file) {
    Str name = base_name(str_trim(file));
    if (str_ends_with(name, S(".yml")))
        name = str_sub(name, 0, name.len - 4);
    else if (str_ends_with(name, S(".yaml")))
        name = str_sub(name, 0, name.len - 5);
    usize dot = STR_NPOS;
    for (usize i = name.len; i > 0; i--) {
        if (name.ptr[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    if (dot == STR_NPOS || dot + 1 >= name.len) return (Str){"", 0};
    Str env = str_sub(name, dot + 1, name.len);
    char *out = arena_push(arena, env.len + 1, 1);
    for (usize i = 0; i < env.len; i++) {
        char c = env.ptr[i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    out[env.len] = 0;
    return (Str){out, env.len};
}

static Str upper(Arena *arena, Str s) {
    char *out = arena_push(arena, s.len + 1, 1);
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    out[s.len] = 0;
    return (Str){out, s.len};
}

static Str label_of(const DockerContainer *c, const char *key) {
    Str v = {"", 0};
    docker_label(c, key, &v);
    return v;
}

// Whether a comma-separated list names `service`; each item is cut at its first ':'
// (Compose's depends_on is "service:condition:restart").
static bool list_names(Str list, Str service) {
    while (list.len) {
        usize comma = str_find_char(list, ',');
        Str item = comma == STR_NPOS ? list : str_sub(list, 0, comma);
        usize colon = str_find_char(item, ':');
        if (colon != STR_NPOS) item = str_sub(item, 0, colon);
        if (str_eq(str_trim(item), service) && service.len) return true;
        if (comma == STR_NPOS) break;
        list = str_sub(list, comma + 1, list.len);
    }
    return false;
}

typedef struct ProjectKey {
    Str name;
    bool pod; // a pod and a Compose project of the same name are two boxes
    u32 node;
} ProjectKey;

static bool same_project(const ProjectKey *x, const ProjectKey *y) {
    return x->pod == y->pod && str_eq(x->name, y->name);
}

static int by_project(const void *a, const void *b) {
    const ProjectKey *x = a, *y = b;
    if (x->pod != y->pod) return x->pod ? 1 : -1;
    int c = str_cmp(x->name, y->name);
    return c ? c : (x->node < y->node ? -1 : x->node > y->node);
}

typedef struct MemberKey {
    Str service, name;
    u32 node;
} MemberKey;

static int by_member(const void *a, const void *b) {
    const MemberKey *x = a, *y = b;
    int c = str_cmp(x->service, y->service);
    if (!c) c = str_cmp(x->name, y->name);
    return c ? c : (x->node < y->node ? -1 : x->node > y->node);
}

static int by_title(const void *a, const void *b) {
    const DockerProject *x = a, *y = b;
    if (x->standalone != y->standalone) return x->standalone ? 1 : -1;
    int c = str_cmp(x->title, y->title);
    return c ? c : str_cmp(x->name, y->name);
}

typedef struct NetKey {
    Str name;
    u32 node;
} NetKey;

static int by_net(const void *a, const void *b) {
    const NetKey *x = a, *y = b;
    int c = str_cmp(x->name, y->name);
    return c ? c : (x->node < y->node ? -1 : x->node > y->node);
}

static int by_link(const void *a, const void *b) {
    const DockerLink *x = a, *y = b;
    if (x->from != y->from) return x->from < y->from ? -1 : 1;
    return x->to < y->to ? -1 : x->to > y->to;
}

// Whether the value names j on network `net`: its service, its name, or an alias there.
static bool value_names(const DockerTopology *t, const DockerNode *nodes, u32 j, Str net,
                        Str value) {
    const DockerContainer *c = nodes[j].c;
    if (docker_names_host(value, t->service[j]) || docker_names_host(value, c->name)) return true;
    for (u32 k = 0; k < c->network_count; k++) {
        if (!str_eq(c->networks[k].name, net)) continue;
        for (u32 a = 0; a < c->networks[k].alias_count; a++)
            if (docker_names_host(value, c->networks[k].aliases[a])) return true;
    }
    const DockerInspect *in = nodes[j].inspect;
    for (u32 k = 0; in && k < in->network_count; k++) {
        if (!str_eq(in->networks[k].name, net)) continue;
        for (u32 a = 0; a < in->networks[k].alias_count; a++)
            if (docker_names_host(value, in->networks[k].aliases[a])) return true;
    }
    return false;
}

static bool has_env(const DockerInspect *in, Str name) {
    for (u32 i = 0; in && i < in->env_count; i++)
        if (str_eq(in->env[i].name, name)) return true;
    return false;
}

static bool traefik_routed(const DockerContainer *c) {
    for (u32 i = 0; i < c->label_count; i++) {
        if (str_eq(c->labels[i].key, S("traefik.enable")) &&
            eq_nocase(c->labels[i].value, S("true")))
            return true;
        if (str_starts_with(c->labels[i].key, S("traefik.http.routers."))) return true;
    }
    return false;
}

// The first rule that links i to j over the shared networks, or 0.
static DockerLinkRule link_rule(const DockerTopology *t, const DockerNode *nodes, u32 i, u32 j,
                                const Str *shared, u32 shared_count) {
    const DockerContainer *a = nodes[i].c, *b = nodes[j].c;
    Str pa = label_of(a, "com.docker.compose.project");
    Str pb = label_of(b, "com.docker.compose.project");
    if (pa.len && str_eq(pa, pb) &&
        list_names(label_of(a, "com.docker.compose.depends_on"),
                   label_of(b, "com.docker.compose.service")))
        return DOCKER_LINK_DEPENDS_ON;
    const DockerInspect *ia = nodes[i].inspect;
    for (u32 e = 0; ia && e < ia->env_count; e++) {
        Str value = ia->env[e].value;
        if (value.len == 0) continue;
        for (u32 n = 0; n < shared_count; n++)
            if (value_names(t, nodes, j, shared[n], value)) return DOCKER_LINK_ENV;
    }
    Str base = docker_image_base(a->image);
    if (eq_nocase(base, S("traefik")) && traefik_routed(b)) return DOCKER_LINK_PROXY;
    if (eq_nocase(base, S("nginx-proxy")) && has_env(nodes[j].inspect, S("VIRTUAL_HOST")))
        return DOCKER_LINK_PROXY;
    if (list_names(label_of(a, "wye.links"), t->service[j])) return DOCKER_LINK_LABEL;
    return 0;
}

void docker_topology_build(Arena *arena, const DockerNode *nodes, u32 count, DockerTopology *out) {
    memset(out, 0, sizeof *out);
    out->node_count = count;
    if (count == 0) return;
    out->project_of = arena_alloc_n(arena, u32, count);
    out->service = arena_alloc_n(arena, Str, count);
    out->kind = arena_alloc_n(arena, DockerKind, count);
    out->icon = arena_alloc_n(arena, DockerIcon, count);
    out->oneoff = arena_alloc_n(arena, bool, count);
    for (u32 i = 0; i < count; i++) {
        const DockerContainer *c = nodes[i].c;
        Str service = label_of(c, "com.docker.compose.service");
        out->service[i] = service.len ? service : c->name;
        out->kind[i] = docker_image_kind(c->image);
        out->icon[i] = docker_icon(out->kind[i], out->service[i], c->image);
        out->oneoff[i] = eq_nocase(label_of(c, "com.docker.compose.oneoff"), S("True"));
    }

    ArenaMark scratch = scratch_begin(arena);
    Arena *s = scratch.arena;

    // Projects: group by the project label.
    ProjectKey *keys = arena_alloc_n(s, ProjectKey, count);
    for (u32 i = 0; i < count; i++) {
        Str project = label_of(nodes[i].c, "com.docker.compose.project");
        bool pod = !project.len && nodes[i].pod.len;
        keys[i] = (ProjectKey){pod ? nodes[i].pod : project, pod, i};
    }
    qsort(keys, count, sizeof *keys, by_project);
    u32 groups = 0;
    for (u32 i = 0; i < count; i++)
        if (i == 0 || !same_project(&keys[i], &keys[i - 1])) groups++;
    out->projects = arena_alloc_n(arena, DockerProject, groups);
    out->project_count = groups;
    MemberKey *members = arena_alloc_n(s, MemberKey, count);
    for (u32 i = 0, g = 0; i < count; g++) {
        u32 end = i;
        while (end < count && same_project(&keys[end], &keys[i])) end++;
        DockerProject *p = &out->projects[g];
        const DockerContainer *first = nodes[keys[i].node].c;
        p->name = keys[i].name;
        p->pod = keys[i].pod;
        p->standalone = p->name.len == 0;
        p->member_count = end - i;
        p->members = arena_alloc_n(arena, u32, p->member_count);
        for (u32 k = i; k < end; k++) {
            u32 n = keys[k].node;
            members[k - i] = (MemberKey){out->service[n], nodes[n].c->name, n};
        }
        qsort(members, p->member_count, sizeof *members, by_member);
        for (u32 k = 0; k < p->member_count; k++) p->members[k] = members[k].node;
        if (p->standalone) {
            p->title = S("Standalone");
        } else if (p->pod) {
            p->title = str_fmt(arena, "pod %.*s", STR_ARG(p->name));
        } else {
            p->config_files = label_of(first, "com.docker.compose.project.config_files");
            p->working_dir = label_of(first, "com.docker.compose.project.working_dir");
            usize comma = str_find_char(p->config_files, ',');
            Str file = comma == STR_NPOS ? p->config_files : str_sub(p->config_files, 0, comma);
            p->file = base_name(str_trim(file));
            Str env = docker_compose_env(arena, p->file);
            p->title = env.len
                           ? str_fmt(arena, "%.*s / %.*s", STR_ARG(upper(s, p->name)), STR_ARG(env))
                           : p->name;
        }
        i = end;
    }
    qsort(out->projects, out->project_count, sizeof *out->projects, by_title);
    for (u32 g = 0; g < out->project_count; g++)
        for (u32 k = 0; k < out->projects[g].member_count; k++)
            out->project_of[out->projects[g].members[k]] = g;

    // Networks: every container's network names, from the list and from its inspect.
    Array(NetKey) nets = {0};
    for (u32 i = 0; i < count; i++) {
        const DockerContainer *c = nodes[i].c;
        for (u32 k = 0; k < c->network_count; k++)
            array_push(&nets, ((NetKey){c->networks[k].name, i}));
        const DockerInspect *in = nodes[i].inspect;
        for (u32 k = 0; in && k < in->network_count; k++)
            array_push(&nets, ((NetKey){in->networks[k].name, i}));
    }
    if (nets.len) qsort(nets.items, nets.len, sizeof *nets.items, by_net);
    // Remove repeats (the same network from the list and the inspect).
    usize w = 0;
    for (usize r = 0; r < nets.len; r++) {
        if (w && str_eq(nets.items[w - 1].name, nets.items[r].name) &&
            nets.items[w - 1].node == nets.items[r].node)
            continue;
        nets.items[w++] = nets.items[r];
    }
    nets.len = w;
    // stamp[j] == i + 1: j was already looked at as a target of i.
    u32 *stamp = arena_alloc_n(s, u32, count);
    Str *shared = arena_alloc_n(s, Str, DOCKER_MAX_NETWORKS * 2);
    Array(DockerLink) links = {0};
    for (u32 i = 0; i < count && links.len < TOPOLOGY_MAX_LINKS; i++) {
        // i's own networks, without repeats.
        Str mine[DOCKER_MAX_NETWORKS * 2];
        u32 mine_count = 0;
        const DockerContainer *c = nodes[i].c;
        const DockerInspect *in = nodes[i].inspect;
        for (u32 k = 0; k < c->network_count + (in ? in->network_count : 0); k++) {
            Str n = k < c->network_count ? c->networks[k].name
                                         : in->networks[k - c->network_count].name;
            bool dup = false;
            for (u32 q = 0; q < mine_count && !dup; q++) dup = str_eq(mine[q], n);
            if (!dup && mine_count < ARRAY_LEN(mine)) mine[mine_count++] = n;
        }
        for (u32 m = 0; m < mine_count; m++) {
            // The first entry of this network in the sorted list.
            usize lo = 0, hi = nets.len;
            while (lo < hi) {
                usize mid = lo + (hi - lo) / 2;
                if (str_cmp(nets.items[mid].name, mine[m]) < 0)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            for (usize r = lo; r < nets.len && str_eq(nets.items[r].name, mine[m]); r++) {
                u32 j = nets.items[r].node;
                if (j == i || stamp[j] == i + 1) continue;
                stamp[j] = i + 1;
                // Every network the two share.
                u32 shared_count = 0;
                const DockerContainer *cj = nodes[j].c;
                const DockerInspect *ij = nodes[j].inspect;
                for (u32 q = 0; q < mine_count; q++) {
                    bool both = false;
                    for (u32 k = 0; k < cj->network_count && !both; k++)
                        both = str_eq(cj->networks[k].name, mine[q]);
                    for (u32 k = 0; ij && k < ij->network_count && !both; k++)
                        both = str_eq(ij->networks[k].name, mine[q]);
                    if (both) shared[shared_count++] = mine[q];
                }
                DockerLinkRule rule = link_rule(out, nodes, i, j, shared, shared_count);
                if (!rule || links.len >= TOPOLOGY_MAX_LINKS) continue;
                DockerLink l = {.from = i, .to = j, .kind = out->kind[j], .rule = rule};
                Str label = rule == DOCKER_LINK_PROXY            ? S("upstream")
                            : out->kind[j] == DOCKER_KIND_BROKER ? S("broker")
                                                                 : out->service[j];
                usize n = MIN(label.len, sizeof l.label - 1);
                while (n > 0 && n < label.len && ((u8)label.ptr[n] & 0xC0) == 0x80) n--;
                memcpy(l.label, label.ptr, n);
                l.label[n] = 0;
                array_push(&links, l);
            }
        }
    }
    array_free(&nets);
    scratch_end(scratch);
    if (links.len) {
        qsort(links.items, links.len, sizeof *links.items, by_link);
        out->links = arena_alloc_n(arena, DockerLink, links.len);
        memcpy(out->links, links.items, links.len * sizeof *links.items);
        out->link_count = (u32)links.len;
    }
    array_free(&links);
}
