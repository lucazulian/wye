// docker/podman: the fourth rule of where Podman listens, the podman program asked. Headless.
//
// When no socket was found (docker/endpoint.h, podman_endpoint_find), the Podman tab makes a
// PodmanService. It runs `podman machine inspect`: a machine that runs (macOS, Windows) gives its
// API socket. When there is no machine at all, as on Linux, it starts
// `podman system service --time=0 unix://<private folder>/p.sock` and waits for the socket to
// appear; that service lives as long as the PodmanService, so as long as the tab. A machine that
// exists but does not run is an error that says how to start it: Wye does not start machines.
//
// Everything Podman says over the socket is then read by docker/engine.c, Podman's API being
// Docker's.
#ifndef WYE_DOCKER_PODMAN_H
#define WYE_DOCKER_PODMAN_H

#include "base/base.h"
#include "base/str.h"

typedef enum PodmanMachine {
    PODMAN_MACHINE_NONE,    // no machine, or the output could not be read
    PODMAN_MACHINE_STOPPED, // machines, none running: name is the first's
    PODMAN_MACHINE_RUNNING, // path is its API socket, name its name
} PodmanMachine;

// Reads what `podman machine inspect` printed: a JSON array of machines, each with Name, State
// and ConnectionInfo.PodmanSocket.Path. The first machine whose State is "running" and whose
// socket is an absolute path that fits wins.
PodmanMachine podman_machine_socket(Str json, char *path, usize path_cap, char *name,
                                    usize name_cap);

typedef enum PodmanServiceState {
    PODMAN_ASKING,   // podman machine inspect is running
    PODMAN_STARTING, // podman system service is running; its socket is not there yet
    PODMAN_READY,    // socket is where Podman answers
    PODMAN_FAILED,   // error says why; not retried
} PodmanServiceState;

typedef struct PodmanService PodmanService;

// program: the podman program, "" for podman on the PATH. `wake` is called from other
// threads when there is something to poll, never after podman_service_free returns.
PodmanService *podman_service_new(const char *program, void (*wake)(void *user), void *user);
// Stops the service it started, removes its private folder, frees everything.
void podman_service_free(PodmanService *s);
// Main thread, once per loop. True when the state changed.
bool podman_service_poll(PodmanService *s, u64 now_ns);
// `ms`, or less while it waits for the service's socket to appear.
u32 podman_service_wait_ms(const PodmanService *s, u32 ms);
PodmanServiceState podman_service_state(const PodmanService *s);
const char *podman_service_socket(const PodmanService *s); // "" until ready
// How the socket was found: "podman machine NAME", or "podman system service, run by Wye".
const char *podman_service_why(const PodmanService *s);
const char *podman_service_error(const PodmanService *s); // "" when none

#endif
