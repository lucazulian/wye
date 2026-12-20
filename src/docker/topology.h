// docker/topology: Compose projects, services, the links between containers and their kinds.
// Headless.
//
// Containers go in the box of their com.docker.compose.project label, else in the box of their
// Podman pod (titled "pod NAME"), else in one "Standalone" box. A link goes from the container that
// uses to the one used (backend -> postgres). For two containers that share a network, a link
// exists when any of:
//   1. the first's com.docker.compose.depends_on names the second's service (same project);
//   2. a value of the first's environment names the second as a whole host: its service name,
//      its container name or one of its aliases on the shared network ("postgres",
//      "postgres:5432", "postgres://u@postgres:5432/app"), never as part of a longer word;
//   3. a proxy routes to it: the second has traefik.enable=true or a traefik.http.routers.*
//      label and the first is a Traefik container, or the second has VIRTUAL_HOST in its
//      environment and the first is an nginx-proxy container (label "upstream");
//   4. the first's wye.links label lists the second's service, separated by commas.
// Across projects only rules 2 to 4 apply. No shared network, no link. A link found by several
// rules is kept once, with the first rule's label.
//
// The kind of a link, its colour, and the icon of the card come from the image's last path
// component without tag or digest, in the table k_service_kinds.
#ifndef WYE_DOCKER_TOPOLOGY_H
#define WYE_DOCKER_TOPOLOGY_H

#include "base/arena.h"
#include "base/base.h"
#include "docker/model.h"

typedef enum DockerKind {
    DOCKER_KIND_OTHER,
    DOCKER_KIND_DATABASE,
    DOCKER_KIND_CACHE,
    DOCKER_KIND_BROKER,
    DOCKER_KIND_PROXY,
    DOCKER_KIND_COUNT
} DockerKind;

// The kind of an image: "postgres:16" and "docker.io/library/postgres@sha256:..." are
// DOCKER_KIND_DATABASE.
DockerKind docker_image_kind(Str image);
const char *docker_kind_name(DockerKind kind); // "database", "cache", "broker", "proxy", "other"
// The image's last path component, without tag or digest.
Str docker_image_base(Str image);

// What a card's icon is, from its kind and its service name.
typedef enum DockerIcon {
    DOCKER_ICON_CONTAINER, // a cube: anything else
    DOCKER_ICON_DATABASE,
    DOCKER_ICON_CACHE,
    DOCKER_ICON_BROKER,
    DOCKER_ICON_PROXY,
    DOCKER_ICON_WORKER, // a name with worker, queue, job, cron, scheduler
    DOCKER_ICON_KEY,    // auth, keycloak, vault, identity, oauth, sso
    DOCKER_ICON_SERVER, // api, backend, server, app, web
} DockerIcon;
DockerIcon docker_icon(DockerKind kind, Str service, Str image);

typedef enum DockerLinkRule {
    DOCKER_LINK_DEPENDS_ON = 1,
    DOCKER_LINK_ENV,
    DOCKER_LINK_PROXY,
    DOCKER_LINK_LABEL,
} DockerLinkRule;

typedef struct DockerLink {
    u32 from, to; // indices into the containers given
    DockerKind kind;
    DockerLinkRule rule;
    char label[64]; // the target's service, or "upstream"
} DockerLink;

typedef struct DockerProject {
    Str name;         // the project label; "" for Standalone
    Str title;        // "SHOP / PROD", "shop", "Standalone"
    Str file;         // the first configuration file's name, without its folder; may be empty
    Str working_dir;  // com.docker.compose.project.working_dir
    Str config_files; // the label as it is: paths separated by commas
    bool standalone;
    bool pod;     // a Podman pod, not a Compose project: name is the pod's
    u32 *members; // indices into the containers, sorted by service then name
    u32 member_count;
} DockerProject;

// One container as the topology sees it.
typedef struct DockerNode {
    const DockerContainer *c;
    const DockerInspect *inspect; // NULL while not known: rules 2 and 3 (env) then do not apply
    Str pod;                      // Podman: its pod; empty for none
} DockerNode;

typedef struct DockerTopology {
    DockerProject *projects; // sorted by title, Standalone last
    u32 project_count;
    u32 *project_of; // per container: its project
    Str *service;    // per container: its service label, else its name
    DockerKind *kind;
    DockerIcon *icon;
    bool *oneoff; // com.docker.compose.oneoff=True
    DockerLink *links;
    u32 link_count;
    u32 node_count;
} DockerTopology;

// Builds the topology in the arena. Environment values are read here and not kept.
void docker_topology_build(Arena *arena, const DockerNode *nodes, u32 count, DockerTopology *out);
// "docker-compose.prod.yml" -> "PROD", "compose.staging.yaml" -> "STAGING", "compose.yml" -> "".
Str docker_compose_env(Arena *arena, Str file);
// Whether `text` names `host` as a whole host: delimited at both ends by the start or end of
// the text or a character that cannot be part of a host name ("postgres_backup" does not name
// "postgres", "postgres:5432" and "u@postgres/db" do).
bool docker_names_host(Str text, Str host);

#endif
