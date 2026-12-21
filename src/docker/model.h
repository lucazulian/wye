// docker/model: what the Docker Engine API says, decoded, and the state of the machine built
// from it. Headless.
//
// Every reply of the daemon is hostile input. The decoders bound every length (names and labels
// are cut at DOCKER_MAX_TEXT bytes, lists at the DOCKER_MAX_* counts), remove control characters
// from what is shown, ignore unknown fields, give missing optional fields their default, and
// return false with a message on malformed input; they never assert on it. What they return
// lives in the caller's arena.
//
// Environment values are decoded into DockerInspect because the detail's Env view shows them.
// They stay in memory: nothing in this module writes them anywhere, and docker_state_text and
// the layout file never hold them.
#ifndef WYE_DOCKER_MODEL_H
#define WYE_DOCKER_MODEL_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define DOCKER_MAX_TEXT 256        // a name, a label's key or value, an image
#define DOCKER_MAX_CONTAINERS 4096 // in one list
#define DOCKER_MAX_LABELS 256      // per container
#define DOCKER_MAX_ENV 1024        // per container
#define DOCKER_MAX_PORTS 64
#define DOCKER_MAX_NETWORKS 32
#define DOCKER_MAX_ALIASES 16 // per network
#define DOCKER_MAX_MOUNTS 64
#define DOCKER_MAX_VALUE KB(8) // an environment value or a command
#define DOCKER_MAX_PODS 1024
#define DOCKER_POD_NAME 128
// The oldest Engine API spoken: Docker 20.10, the first with one-shot stats.
#define DOCKER_API_MAJOR 1
#define DOCKER_API_MINOR 41
#define DOCKER_API_PREFIX "/v1.41"

typedef enum DockerState {
    DOCKER_CREATED,
    DOCKER_RUNNING,
    DOCKER_PAUSED,
    DOCKER_RESTARTING,
    DOCKER_REMOVING,
    DOCKER_EXITED,
    DOCKER_DEAD,
    DOCKER_STATE_COUNT
} DockerState;

// "running" -> DOCKER_RUNNING; anything unknown is DOCKER_EXITED.
DockerState docker_state_parse(Str text);
const char *docker_state_name(DockerState s);
// Stopped, exited or dead: drawn with container_stopped.
bool docker_state_stopped(DockerState s);

typedef enum DockerHealth {
    DOCKER_HEALTH_NONE, // no health check
    DOCKER_HEALTH_STARTING,
    DOCKER_HEALTH_HEALTHY,
    DOCKER_HEALTH_UNHEALTHY,
} DockerHealth;

typedef struct DockerLabel {
    Str key, value;
} DockerLabel;

typedef struct DockerPort {
    u16 private_port, public_port; // public 0: not published
    Str ip;                        // "0.0.0.0", "::", may be empty
    Str type;                      // "tcp", "udp"
} DockerPort;

typedef struct DockerNetwork {
    Str name;
    Str address; // IPv4, may be empty
    Str aliases[DOCKER_MAX_ALIASES];
    u32 alias_count;
} DockerNetwork;

typedef struct DockerMount {
    Str type; // "bind", "volume", "tmpfs"
    Str source, destination;
    bool read_only;
} DockerMount;

// One element of GET /containers/json.
typedef struct DockerContainer {
    Str id;    // the full id, 64 hex digits
    Str name;  // the first name, without its leading '/'
    Str image; // as given ("postgres:16", "ghcr.io/org/app@sha256:...")
    Str image_id;
    Str command;
    i64 created; // seconds since 1970
    DockerState state;
    Str status; // "Up 3 hours (healthy)"
    DockerLabel *labels;
    u32 label_count;
    DockerPort *ports;
    u32 port_count;
    DockerNetwork *networks;
    u32 network_count;
    DockerMount *mounts;
    u32 mount_count;
} DockerContainer;

// A label's value; false when the container has no such label.
bool docker_label(const DockerContainer *c, const char *key, Str *value);
// Whether a name or an id the engine gave can stand as an argument of the docker program: not
// empty, not beginning with a dash (an option, even quoted), no control characters.
bool docker_argument_ok(Str word);

typedef struct DockerEnv {
    Str name, value; // value: in memory only, see the top of this file
} DockerEnv;

// GET /containers/{id}/json: what the list does not say.
typedef struct DockerInspect {
    Str id;
    DockerEnv *env;
    u32 env_count;
    DockerNetwork *networks; // with aliases
    u32 network_count;
    DockerHealth health;
    Str health_log;     // the output of the last check, cut
    Str health_test;    // the check's command, joined by spaces; empty without one
    u64 memory_limit;   // HostConfig.Memory, bytes; 0 none
    u64 nano_cpus;      // HostConfig.NanoCpus; 0 none
    Str restart_policy; // "no", "always", "unless-stopped", "on-failure"
    Str command;        // Path and Args, joined by spaces
    Str created;        // as Docker writes it, RFC 3339
    Str started_at;     // State.StartedAt
    i32 exit_code;      // State.ExitCode
    bool tty;
} DockerInspect;

// GET /containers/{id}/stats?stream=false&one-shot=true: the counters.
typedef struct DockerStats {
    u64 cpu_total;       // cpu_stats.cpu_usage.total_usage, ns
    u64 system;          // cpu_stats.system_cpu_usage, ns
    u32 online_cpus;     // cpu_stats.online_cpus, else the length of percpu_usage, else 1
    u64 memory_usage;    // memory_stats.usage
    u64 memory_inactive; // memory_stats.stats.inactive_file (v2) or total_inactive_file (v1)
    u64 memory_limit;    // memory_stats.limit
    bool valid;          // the reply had cpu and memory counters
} DockerStats;

// The CPU share between two samples, as `docker stats` computes it:
// (cpu_total - prev.cpu_total) / (system - prev.system) * online_cpus * 100. Negative when it
// cannot be told (no previous sample, counters that went backwards, no time passed).
f64 docker_cpu_percent(const DockerStats *prev, const DockerStats *cur);
// usage - inactive_file, never below 0.
u64 docker_memory_bytes(const DockerStats *s);

typedef enum DockerEventKind {
    DOCKER_EV_OTHER,
    DOCKER_EV_CREATE,
    DOCKER_EV_START,
    DOCKER_EV_STOP,
    DOCKER_EV_DIE,
    DOCKER_EV_KILL,
    DOCKER_EV_RESTART,
    DOCKER_EV_PAUSE,
    DOCKER_EV_UNPAUSE,
    DOCKER_EV_HEALTH, // health_status: ...
    DOCKER_EV_DESTROY,
    DOCKER_EV_RENAME,
} DockerEventKind;

// One line of GET /events.
typedef struct DockerEvent {
    DockerEventKind kind;
    Str action; // as sent ("health_status: healthy")
    Str id;     // the container's
    Str name;   // Actor.Attributes.name, may be empty
    i64 time;   // seconds
    i64 time_nano;
} DockerEvent;

typedef struct DockerVersion {
    Str version;     // "27.3.1"
    Str api_version; // "1.47"
    Str os, arch;
    u32 api_major, api_minor;
} DockerVersion;

// GET /libpod/pods/json, Podman's own API: a pod and the containers in it.
typedef struct DockerPod {
    Str id, name;
    Str infra_id;    // its infra container; "" without one
    Str *containers; // ids
    u32 container_count;
} DockerPod;

// The decoders. On failure *error (may be NULL) says why, in the arena.
bool docker_decode_list(Arena *arena, Str json, DockerContainer **out, u32 *count, Str *error);
bool docker_decode_pods(Arena *arena, Str json, DockerPod **out, u32 *count, Str *error);
bool docker_decode_inspect(Arena *arena, Str json, DockerInspect *out, Str *error);
bool docker_decode_stats(Arena *scratch, Str json, DockerStats *out, Str *error);
bool docker_decode_event(Arena *arena, Str json, DockerEvent *out, Str *error);
bool docker_decode_version(Arena *arena, Str json, DockerVersion *out, Str *error);
// The message of an error reply ({"message": "..."}), or the body itself cut, cleaned.
Str docker_error_message(Arena *arena, Str body);
// Whether a version is at least DOCKER_API_MAJOR.DOCKER_API_MINOR.
bool docker_api_supported(const DockerVersion *v);

// --- the machine ------------------------------------------------------------------------------

// CPU and memory of the last ten minutes, one sample per stats reply.
#define DOCKER_STATS_RING 600
#define DOCKER_STATS_WINDOW_NS (600ull * 1000000000ull)

typedef enum DockerFlash {
    DOCKER_FLASH_NONE,
    DOCKER_FLASH_START,   // green
    DOCKER_FLASH_STOP,    // red: stop, die, kill
    DOCKER_FLASH_RESTART, // amber
} DockerFlash;

#define DOCKER_FLASH_NS (800ull * 1000000ull)
#define DOCKER_EVENT_LOG 8 // events kept per container for the detail's header

typedef struct DockerEventNote {
    i64 time; // seconds
    char action[48];
} DockerEventNote;

// A container as the machine knows it: the last list's entry, its inspect, its stats.
typedef struct DockerEntry {
    DockerContainer c;         // strings in `arena`
    char pod[DOCKER_POD_NAME]; // Podman: the pod it is in; "" for none
    bool infra;                // Podman: the pod's own container, which only holds namespaces
    Arena *arena;              // the list entry, copied
    DockerInspect *inspect;    // NULL until asked and answered; strings in inspect_arena
    Arena *inspect_arena;
    bool inspect_wanted; // to be asked again (new, or an event on it)
    // Stats.
    DockerStats prev;
    bool has_prev;
    f64 cpu;          // percent, -1 unknown
    u64 memory;       // bytes, of the last sample
    u64 memory_limit; // of the last sample
    u64 sample_ns[DOCKER_STATS_RING];
    f32 cpu_ring[DOCKER_STATS_RING];
    f32 memory_ring[DOCKER_STATS_RING]; // megabytes
    u32 ring_head, ring_count;
    u64 stats_due_ns; // when to ask again
    bool stats_busy;  // a request is on its way
    // Events.
    DockerFlash flash;
    u64 flash_ns;            // when it began, os_now_ns
    u64 restarting_since_ns; // DOCKER_RESTARTING: since when, for the card's timer
    DockerEventNote events[DOCKER_EVENT_LOG];
    u32 event_count; // the last DOCKER_EVENT_LOG, the latest last
    bool seen;       // marked while merging
} DockerEntry;

// Which pod a container is in, as the last GET /libpod/pods/json said.
typedef struct DockerPodMember {
    char id[80];
    char pod[DOCKER_POD_NAME];
    bool infra;
} DockerPodMember;

typedef struct DockerMachine {
    Array(DockerEntry *) entries; // sorted by name
    Array(DockerPodMember) pods;  // Podman; applied to the entries as they come
    u64 generation;       // bumped when the list or an inspect changes: topology and layout follow
    u64 stats_generation; // bumped by every stats sample
} DockerMachine;

void docker_machine_free(DockerMachine *m);
// Merges a new list into the machine: new containers get an entry (and want an inspect), known
// ones keep their inspect, stats and events, gone ones are dropped. Copies what it keeps.
void docker_machine_merge(DockerMachine *m, const DockerContainer *list, u32 count, u64 now_ns);
DockerEntry *docker_machine_find(DockerMachine *m, Str id);
// Podman's pods: the entries' pod and infra set from them, and kept for entries still to come.
void docker_machine_set_pods(DockerMachine *m, const DockerPod *pods, u32 count);
// An inspect reply for a container: copied into the entry.
void docker_machine_set_inspect(DockerMachine *m, const DockerInspect *inspect);
// A stats reply: CPU from the previous sample, memory, a ring sample.
void docker_machine_add_stats(DockerMachine *m, Str id, const DockerStats *s, u64 now_ns);
// The ring laid out in time for a chart: `slots` columns `slot_ns` wide, the last one ending at
// now_ns, oldest first. A column holds the reading taken in it, the latest when there are two.
// A column between two readings at most one and a half columns apart holds the later one, so
// that readings late by a little leave no hole. Any other column is a gap: -1. Readings stop
// while a card is out of view, and the pause shows as gaps rather than closing up.
void docker_stats_columns(const DockerEntry *e, u64 now_ns, u64 slot_ns, u32 slots, f32 *cpu,
                          f32 *memory);
// An event: the flash, the restarting timer, the entry's event log. True when the list should be
// asked for again.
bool docker_machine_event(DockerMachine *m, const DockerEvent *e, u64 now_ns);
// Running containers, and all; a pod's infra container is not counted, as it is not shown.
void docker_machine_counts(const DockerMachine *m, u32 *running, u32 *total);
// The sum of the last CPU (percent) and memory (bytes) of every running container.
void docker_machine_totals(const DockerMachine *m, f64 *cpu, u64 *memory);

// A scene for the benchmark and the tests: `projects` Compose projects of `per_project`
// containers each, with images of every kind, links through depends_on and the environment,
// published ports and stats. Deterministic.
void docker_machine_generate(DockerMachine *m, u32 projects, u32 per_project, u64 now_ns);

// Removes control characters and cuts at DOCKER_MAX_TEXT bytes, on a UTF-8 boundary.
Str docker_clean(Arena *arena, Str text, usize max);

#endif
