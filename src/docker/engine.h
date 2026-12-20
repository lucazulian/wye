// docker/engine: requests to the Docker Engine API over its Unix socket, queued and polled by
// the main thread. Headless.
//
// The engine is made when the Containers tab opens and freed when it closes: nothing talks to
// the socket before or after. It asks GET /_ping and GET /version first and refuses a daemon
// older than API 1.41; then the list (GET /containers/json?all=1) at once, after every event and
// every DOCKER_LIST_INTERVAL_MS as a safety net, an inspect for every new container and after
// its events, one-shot stats for the running containers the caller says are visible, and keeps
// GET /events open. The events stream is silent when nothing happens, so the HTTP client's idle
// timeout ends it; it is opened again with since= the time of the last event received, so no
// event is lost. A stream that fails is reopened after a growing delay (1 s up to 30 s).
//
// At most DOCKER_MAX_IN_FLIGHT requests are on their way (the events stream not counted), each
// on the HTTP client's own thread; the main thread reads the results in docker_engine_poll and
// never waits. Every request carries a serial: a reply that arrives after the list was asked
// again is merged by id, and one for a container that is gone is dropped.
#ifndef WYE_DOCKER_ENGINE_H
#define WYE_DOCKER_ENGINE_H

#include "base/base.h"
#include "docker/model.h"

#define DOCKER_MAX_IN_FLIGHT 8
#define DOCKER_LIST_INTERVAL_MS 10000
#define DOCKER_STATS_MIN_MS 1000
#define DOCKER_STATS_MAX_MS 30000

typedef enum DockerEngineState {
    DOCKER_CONNECTING, // _ping and /version on their way
    DOCKER_READY,      // the daemon answered and is recent enough
    DOCKER_FAILED,     // error says why; retried after a delay
    DOCKER_TOO_OLD,    // error has the daemon's version; not retried
} DockerEngineState;

// Podman's own API, for its pods; version 4.0 is the oldest Podman 5 still serves.
#define PODMAN_API_PREFIX "/v4.0.0"

typedef struct DockerEngineOptions {
    const char *socket; // the Unix socket's path
    bool pods;          // Podman: its pods too, after every list (GET /libpod/pods/json)
    bool stats;         // ask for stats at all
    u32 stats_interval_ms;
    // For the tests: the HTTP client's idle timeout on the events stream (0: its default), and
    // the delays before reopening it.
    u32 events_idle_ms;
    u32 retry_min_ms, retry_max_ms;
} DockerEngineOptions;

typedef enum DockerAction {
    DOCKER_ACT_START,
    DOCKER_ACT_STOP,
    DOCKER_ACT_RESTART,
    DOCKER_ACT_REMOVE, // DELETE /containers/{id}, never with v=1: volumes stay
} DockerAction;
const char *docker_action_name(DockerAction a); // "start", "stop", "restart", "remove"

// Something the caller may want to say, read with docker_engine_notice.
typedef struct DockerNotice {
    enum { DOCKER_NOTICE_ACTION, DOCKER_NOTICE_ERROR } kind;
    DockerAction action;
    bool ok;
    char id[80];
    char message[256]; // the daemon's message when an action failed
} DockerNotice;

typedef struct DockerEngine DockerEngine;

// Starts connecting. `wake` is called from other threads when there is something to poll,
// never after docker_engine_free returns. Everything in options is copied.
DockerEngine *docker_engine_new(const DockerEngineOptions *options, void (*wake)(void *user),
                                void *user);
// Stops every request, the events stream included, and frees everything.
void docker_engine_free(DockerEngine *e);
// Changes the stats options of a running engine.
void docker_engine_set_stats(DockerEngine *e, bool on, u32 interval_ms);
// Main thread, once per loop: reads what arrived, starts what is due. True when the machine
// or the state changed.
bool docker_engine_poll(DockerEngine *e, u64 now_ns);
// How long the loop may sleep before the next thing falls due (a stats round, the safety-net
// list, a reopen): `ms`, or less.
u32 docker_engine_wait_ms(DockerEngine *e, u32 ms, u64 now_ns);
DockerEngineState docker_engine_state(const DockerEngine *e);
const char *docker_engine_error(const DockerEngine *e);            // "" when none
const DockerVersion *docker_engine_version(const DockerEngine *e); // NULL before /version
// The containers and their stats; valid until the next poll.
DockerMachine *docker_engine_machine(DockerEngine *e);
// The containers whose stats are wanted now (visible or selected cards), by id. Copied.
void docker_engine_set_visible(DockerEngine *e, const Str *ids, u32 count);
// Asks for the list again now.
void docker_engine_refresh(DockerEngine *e);
// An action on a container. Its outcome comes as a notice; the change itself through events.
void docker_engine_action(DockerEngine *e, DockerAction action, Str id);
bool docker_engine_notice(DockerEngine *e, DockerNotice *out);
// Whether the events stream is open now.
bool docker_engine_listening(const DockerEngine *e);
// Whether something is still to come before the machine is whole: the daemon's first answers,
// a list or an inspect asked or due, a request on its way. The events stream does not count.
bool docker_engine_busy(const DockerEngine *e);
// For the tests: requests started so far, and the most that were ever on their way at once.
u64 docker_engine_requests(const DockerEngine *e);
u32 docker_engine_peak_in_flight(const DockerEngine *e);

#endif
