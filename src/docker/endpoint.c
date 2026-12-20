#include "docker/endpoint.h"

#include "base/arena.h"
#include "base/json.h"
#include "base/sha256.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_known_sockets[] = {
    "~/.docker/run/docker.sock",     "/var/run/docker.sock",        "$XDG_RUNTIME_DIR/docker.sock",
    "~/.colima/default/docker.sock", "~/.orbstack/run/docker.sock", NULL,
};

static const char *const k_podman_sockets[] = {
    "$XDG_RUNTIME_DIR/podman/podman.sock",
    "/run/podman/podman.sock",
    NULL,
};

const char *docker_rule_name(DockerRule rule) {
    switch (rule) {
    case DOCKER_RULE_SETTINGS:
        return "settings";
    case DOCKER_RULE_ENV:
        return "DOCKER_HOST";
    case DOCKER_RULE_CONTEXT:
        return "context";
    case DOCKER_RULE_SOCKET:
        return "socket";
    case DOCKER_RULE_PROGRAM:
        return "program";
    case DOCKER_RULE_NONE:
        break;
    }
    return "none";
}

static bool set(const char *s) {
    return s && s[0];
}

void docker_lookup_from_env(DockerLookup *lookup, const char *setting) {
    *lookup = (DockerLookup){
        .setting = setting,
        .docker_host = getenv("DOCKER_HOST"),
        .container_host = getenv("CONTAINER_HOST"),
        .docker_config = getenv("DOCKER_CONFIG"),
        .docker_context = getenv("DOCKER_CONTEXT"),
        .home = getenv("HOME"),
        .xdg_runtime_dir = getenv("XDG_RUNTIME_DIR"),
    };
}

bool docker_host_path(Str host, char *path, usize cap, const char **error) {
    host = str_trim(host);
    if (str_starts_with(host, S("unix://"))) {
        Str p = str_sub(host, 7, host.len);
        if (p.len == 0 || p.ptr[0] != '/') {
            if (error) *error = "a unix:// host needs an absolute path (unix:///path)";
            return false;
        }
        if (p.len >= cap) {
            if (error) *error = "the socket's path is too long";
            return false;
        }
        for (usize i = 0; i < p.len; i++) {
            if ((u8)p.ptr[i] < 0x20) {
                if (error) *error = "the socket's path holds a control character";
                return false;
            }
        }
        memcpy(path, p.ptr, p.len);
        path[p.len] = 0;
        return true;
    }
    if (error) {
        if (str_starts_with(host, S("tcp://")))
            *error = "tcp:// hosts are not supported: Wye only talks to Docker over a Unix socket";
        else if (str_starts_with(host, S("ssh://")))
            *error = "ssh:// hosts are not supported: Wye only talks to Docker over a Unix socket";
        else
            *error = "not a unix:// host";
    }
    return false;
}

// "~/x" under home, "$XDG_RUNTIME_DIR/x" under that folder. False when what it needs is unset.
static bool expand(const DockerLookup *l, const char *p, char *out, usize cap) {
    int n;
    if (!strncmp(p, "~/", 2)) {
        if (!set(l->home)) return false;
        n = snprintf(out, cap, "%s/%s", l->home, p + 2);
    } else if (!strncmp(p, "$XDG_RUNTIME_DIR/", 17)) {
        if (!set(l->xdg_runtime_dir)) return false;
        n = snprintf(out, cap, "%s/%s", l->xdg_runtime_dir, p + 17);
    } else {
        n = snprintf(out, cap, "%s", p);
    }
    return n > 0 && (usize)n < cap;
}

// The folder of Docker's configuration: $DOCKER_CONFIG, else ~/.docker.
static bool config_dir(const DockerLookup *l, char *out, usize cap) {
    int n;
    if (set(l->docker_config))
        n = snprintf(out, cap, "%s", l->docker_config);
    else if (set(l->home))
        n = snprintf(out, cap, "%s/.docker", l->home);
    else
        return false;
    return n > 0 && (usize)n < cap;
}

// A path as it is shown: under home it starts with "~/".
static void show_path(const DockerLookup *l, const char *path, char *out, usize cap) {
    usize h = set(l->home) ? strlen(l->home) : 0;
    if (h && !strncmp(path, l->home, h) && path[h] == '/')
        snprintf(out, cap, "~%s", path + h);
    else
        snprintf(out, cap, "%s", path);
}

// `path` may be out->path itself, already filled: it is then left as it is.
static bool found(DockerEndpoint *out, DockerRule rule, const char *path) {
    out->rule = rule;
    out->ok = true;
    if (path != out->path) snprintf(out->path, sizeof out->path, "%s", path);
    return true;
}

static bool refused(DockerEndpoint *out, DockerRule rule, const char *where, const char *why) {
    out->rule = rule;
    out->ok = false;
    out->path[0] = 0;
    snprintf(out->error, sizeof out->error, "%s: %s", where, why);
    return false;
}

// Rule 3. Returns 1 when it chose the endpoint, -1 when it refused one, 0 when it does not
// apply (no context, the default one, or files missing; out->error then says what was missing).
static int from_context(const DockerLookup *l, DockerEndpoint *out) {
    char dir[1024];
    if (!config_dir(l, dir, sizeof dir)) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    int result = 0;
    char path[1200], shown[1200];
    Str name = {0};
    if (set(l->docker_context)) {
        name = str_from_cstr(l->docker_context);
    } else {
        snprintf(path, sizeof path, "%s/config.json", dir);
        Str text;
        if (os_read_file(a, path, &text)) {
            JsonValue *v = json_parse(a, text, NULL);
            name = json_str(json_get(v, "currentContext"), S(""));
        }
    }
    // Docker's default context is DOCKER_HOST or the default socket: the next rules.
    if (name.len == 0 || str_eq(name, S("default"))) goto done;
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, name.ptr, name.len);
    sha256_finish(&h, hex);
    snprintf(path, sizeof path, "%s/contexts/meta/%s/meta.json", dir, hex);
    show_path(l, path, shown, sizeof shown);
    Str text;
    JsonValue *meta = os_read_file(a, path, &text) ? json_parse(a, text, NULL) : NULL;
    Str host = json_str(json_path(meta, "Endpoints.docker.Host"), S(""));
    if (host.len == 0) {
        snprintf(out->error, sizeof out->error, "context %.*s: no Docker host in %s",
                 (int)MIN(name.len, 64), name.ptr, shown);
        goto done;
    }
    char where[256];
    snprintf(where, sizeof where, "context %.*s", (int)MIN(name.len, 64), name.ptr);
    const char *error = NULL;
    char sock[1024];
    if (!docker_host_path(host, sock, sizeof sock, &error)) {
        refused(out, DOCKER_RULE_CONTEXT, where, error);
        result = -1;
        goto done;
    }
    found(out, DOCKER_RULE_CONTEXT, sock);
    snprintf(out->why, sizeof out->why, "%s (%s)", where, shown);
    result = 1;
done:
    scratch_end(scratch);
    return result;
}

// The first of the sockets that exists.
static bool from_sockets(const DockerLookup *l, const char *const *list, DockerEndpoint *out) {
    for (usize i = 0; list[i]; i++) {
        char path[1024];
        if (!expand(l, list[i], path, sizeof path)) continue;
        FileInfo info = os_file_info(path);
        if (!info.exists || info.is_dir) continue;
        char shown[1024];
        show_path(l, path, shown, sizeof shown);
        snprintf(out->why, sizeof out->why, "socket %s", shown);
        // A context that was missing its files is not an error once a socket answers for it.
        out->error[0] = 0;
        return found(out, DOCKER_RULE_SOCKET, path);
    }
    return false;
}

// Rules 1 and 2, Docker's or Podman's: the setting, then the environment variable. Returns 1
// when one chose the endpoint, -1 when it was refused, 0 when neither is set.
static int from_asked(const DockerLookup *l, const char *setting_name, const char *env_name,
                      const char *env, DockerEndpoint *out) {
    const char *error = NULL;
    if (set(l->setting)) {
        char where[96];
        snprintf(where, sizeof where, "%s in the settings", setting_name);
        if (!docker_host_path(str_from_cstr(l->setting), out->path, sizeof out->path, &error)) {
            refused(out, DOCKER_RULE_SETTINGS, where, error);
            return -1;
        }
        snprintf(out->why, sizeof out->why, "%s", where);
        found(out, DOCKER_RULE_SETTINGS, out->path);
        return 1;
    }
    if (set(env)) {
        // The person asked for this host: it is not skipped for a socket when refused.
        if (!docker_host_path(str_from_cstr(env), out->path, sizeof out->path, &error)) {
            refused(out, DOCKER_RULE_ENV, env_name, error);
            return -1;
        }
        snprintf(out->why, sizeof out->why, "%s", env_name);
        found(out, DOCKER_RULE_ENV, out->path);
        return 1;
    }
    return 0;
}

bool podman_endpoint_find(const DockerLookup *l, DockerEndpoint *out) {
    memset(out, 0, sizeof *out);
    int asked = from_asked(l, "podman.host", "CONTAINER_HOST", l->container_host, out);
    if (asked != 0) return asked > 0;
    if (from_sockets(l, l->sockets ? l->sockets : k_podman_sockets, out)) return true;
    out->rule = DOCKER_RULE_NONE;
    return false;
}

bool docker_endpoint_find(const DockerLookup *l, DockerEndpoint *out) {
    memset(out, 0, sizeof *out);
    int asked = from_asked(l, "containers.host", "DOCKER_HOST", l->docker_host, out);
    if (asked != 0) return asked > 0;
    int c = from_context(l, out);
    if (c != 0) return c > 0;
    if (from_sockets(l, l->sockets ? l->sockets : k_known_sockets, out)) return true;
    out->rule = DOCKER_RULE_NONE;
    if (!out->error[0])
        snprintf(out->error, sizeof out->error,
                 "Docker was not found: no DOCKER_HOST, no Docker context, and none of the usual "
                 "sockets exists");
    return false;
}
