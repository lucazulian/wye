// docker/endpoint: where Docker listens. Headless.
//
// The first rule that applies wins:
//   1. "containers": {"host": "unix:///path"} in the settings
//   2. DOCKER_HOST, when it is unix://
//   3. the current Docker context: currentContext in $DOCKER_CONFIG/config.json (else
//      ~/.docker/config.json), then Endpoints.docker.Host in
//      ~/.docker/contexts/meta/<hex SHA-256 of the context name>/meta.json (under
//      $DOCKER_CONFIG when it is set)
//   4. the first of the known sockets that exists: ~/.docker/run/docker.sock (Docker Desktop on
//      macOS), /var/run/docker.sock, $XDG_RUNTIME_DIR/docker.sock (rootless),
//      ~/.colima/default/docker.sock, ~/.orbstack/run/docker.sock
//
// Podman's rules, for the Podman tab (podman_endpoint_find):
//   1. "podman": {"host": "unix:///path"} in the settings
//   2. CONTAINER_HOST, when it is unix://
//   3. the first of the known sockets that exists: $XDG_RUNTIME_DIR/podman/podman.sock (rootless),
//      /run/podman/podman.sock
// When none applies the podman program is asked (docker/podman.h): that is the fourth rule.
//
// tcp:// and ssh:// hosts are refused with a message, wherever they come from. Nothing here
// connects: the engine does, and says why it failed.
#ifndef WYE_DOCKER_ENDPOINT_H
#define WYE_DOCKER_ENDPOINT_H

#include "base/base.h"
#include "base/str.h"

typedef enum DockerRule {
    DOCKER_RULE_NONE, // nothing found
    DOCKER_RULE_SETTINGS,
    DOCKER_RULE_ENV,
    DOCKER_RULE_CONTEXT,
    DOCKER_RULE_SOCKET,
    DOCKER_RULE_PROGRAM, // Podman: the socket the podman program gave or serves
} DockerRule;

// What the rules look at, so that the tests can give a fake home folder and environment.
// NULL or "" for a value that is not set.
typedef struct DockerLookup {
    const char *setting;         // "containers.host"
    const char *docker_host;     // DOCKER_HOST
    const char *container_host;  // CONTAINER_HOST, Podman's
    const char *docker_config;   // DOCKER_CONFIG
    const char *docker_context;  // DOCKER_CONTEXT, which overrides currentContext
    const char *home;            // HOME
    const char *xdg_runtime_dir; // XDG_RUNTIME_DIR
    // The known sockets, in order; NULL for the list of the top of this file. Paths starting
    // with "~/" are under home. Ends with NULL.
    const char *const *sockets;
} DockerLookup;

typedef struct DockerEndpoint {
    DockerRule rule;
    bool ok;         // path is set
    char path[1024]; // the socket
    char why[512];   // how it was chosen: "DOCKER_HOST", "context colima (~/.docker/...)"
    char error[512]; // when not ok, or when a rule was refused before another applied
} DockerEndpoint;

// Fills the lookup from this process's environment and the setting (may be NULL).
void docker_lookup_from_env(DockerLookup *lookup, const char *setting);
// Applies the rules. False, with out->error, when no endpoint was found or the one that applies
// is refused (a tcp:// DOCKER_HOST is not skipped for a socket: the person asked for it).
bool docker_endpoint_find(const DockerLookup *lookup, DockerEndpoint *out);
// "unix:///path" into the path. False, with a message, for anything else.
bool docker_host_path(Str host, char *path, usize cap, const char **error);
const char *docker_rule_name(DockerRule rule);
// Podman's rules 1 to 3, with lookup->setting as "podman.host". False with out->rule
// DOCKER_RULE_NONE and no error when none applies: the podman program is then asked. False with
// an error when the one that applies is refused.
bool podman_endpoint_find(const DockerLookup *lookup, DockerEndpoint *out);

#endif
