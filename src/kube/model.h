// kube/model: what the Kubernetes API says, decoded, and the state of the cluster built from it.
// Headless.
//
// Every reply is hostile input. The decoders bound every length (names, labels and images are
// cut at KUBE_MAX_TEXT bytes, lists at the KUBE_MAX_* counts), remove control characters from
// what is shown, ignore unknown fields, give missing optional fields their default, and return
// false with a message on malformed input; they never assert on it. Secrets are never asked
// for, and nothing decoded here is a secret's value.
//
// The cluster holds, per kind, the objects of the last list and of the watch events that
// followed it, each in its own arena so that one can be replaced alone.
#ifndef WYE_KUBE_MODEL_H
#define WYE_KUBE_MODEL_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define KUBE_MAX_TEXT 256     // a name, a label's key or value, an image
#define KUBE_MAX_MESSAGE 1024 // a condition's or an event's message
#define KUBE_MAX_ITEMS 20000  // in one list
#define KUBE_MAX_LABELS 128   // per object, and per selector
#define KUBE_MAX_LIST 64      // owners, containers, ports, conditions, rules of one object

typedef enum KubeKind {
    KUBE_NAMESPACE,
    KUBE_NODE,
    KUBE_POD,
    KUBE_DEPLOYMENT,
    KUBE_STATEFULSET,
    KUBE_DAEMONSET,
    KUBE_REPLICASET,
    KUBE_JOB,
    KUBE_CRONJOB,
    KUBE_SERVICE,
    KUBE_INGRESS,
    KUBE_EVENT,
    KUBE_KIND_COUNT
} KubeKind;

// "Deployment"; the path that lists every object of the kind in every namespace,
// "/apis/apps/v1/deployments".
const char *kube_kind_name(KubeKind kind);
const char *kube_kind_path(KubeKind kind);
// "Deployment" -> KUBE_DEPLOYMENT; false for a kind not followed here.
bool kube_kind_parse(Str name, KubeKind *out);

typedef struct KubeLabel {
    Str key, value;
} KubeLabel;

typedef struct KubeOwner {
    Str kind, name;
    bool controller;
} KubeOwner;

typedef struct KubeCondition {
    Str type, status, reason, message;
} KubeCondition;

typedef struct KubePort {
    Str name, protocol;
    i32 port, target, node_port; // a target given by name is 0, its name in `name`
} KubePort;

// A container of a pod, or of a workload's pod template.
typedef struct KubeContainer {
    Str name, image;
    bool ready;
    u32 restarts;
    Str state;  // "running", "waiting", "terminated"; "" in a template
    Str reason; // CrashLoopBackOff, ImagePullBackOff, OOMKilled, Completed...
} KubeContainer;

// A rule of an Ingress: a host and path sent to a Service.
typedef struct KubeRoute {
    Str host, path, service;
    i32 port;
} KubeRoute;

typedef struct KubeObject {
    KubeKind kind;
    Str uid, name, ns, resource_version;
    i64 created; // seconds since 1970, 0 when unknown
    KubeLabel *labels;
    u32 label_count;
    KubeOwner *owners;
    u32 owner_count;
    KubeCondition *conditions;
    u32 condition_count;
    // A pod's containers, or a workload's template.
    KubeContainer *containers;
    u32 container_count;
    // A workload's selector (matchLabels), a Service's selector; a workload's template labels.
    KubeLabel *selector;
    u32 selector_count;
    KubeLabel *template_labels;
    u32 template_label_count;
    // Workloads: what is wanted and what is there. A DaemonSet's desired is the number of nodes
    // it should run on; a Job's are its completions and active pods.
    i32 desired, ready, updated, available;
    // Pod.
    Str phase, node, pod_ip, reason; // reason: the pod's, or its first container's that waits
    bool deleting;                   // deletionTimestamp is set
    // Job: succeeded and failed pods. CronJob: its schedule, and whether it is suspended.
    i32 succeeded, failed;
    Str schedule;
    bool suspended;
    // Service.
    Str service_type, cluster_ip;
    KubePort *ports;
    u32 port_count;
    // Ingress.
    KubeRoute *routes;
    u32 route_count;
    // Node.
    bool node_ready;
    Str kubelet;
    // Event: what it is about, and what it says.
    Str involved_kind, involved_name, event_type, event_reason, message;
    i64 last_seen;
    u32 count;
} KubeObject;

// One object of a list's items or a watch event, as JSON already parsed by the caller, into
// out (strings in arena). False with a message when it is not an object or has no name.
typedef struct JsonValue JsonValue;
bool kube_decode_object(Arena *arena, const JsonValue *v, KubeKind kind, KubeObject *out,
                        Str *error);

// A list reply: its items and the resourceVersion to watch from. Strings in arena.
typedef struct KubeList {
    KubeObject *items;
    u32 count;
    Str resource_version;
} KubeList;
bool kube_decode_list(Arena *arena, Str json, KubeKind kind, KubeList *out, Str *error);

typedef enum KubeWatchType {
    KUBE_WATCH_ADDED,
    KUBE_WATCH_MODIFIED,
    KUBE_WATCH_DELETED,
    KUBE_WATCH_BOOKMARK, // only a newer resourceVersion
    KUBE_WATCH_ERROR,    // code: 410 when the resourceVersion is too old, list again
} KubeWatchType;

typedef struct KubeWatchEvent {
    KubeWatchType type;
    KubeObject object; // ADDED, MODIFIED, DELETED; resource_version alone for BOOKMARK
    i32 code;          // ERROR
    Str message;       // ERROR
} KubeWatchEvent;
// One line of a watch stream.
bool kube_decode_watch_event(Arena *arena, Str line, KubeKind kind, KubeWatchEvent *out,
                             Str *error);

// The kubeconfig as `kubectl config view -o json` prints it: the contexts, and the current one.
typedef struct KubeContext {
    Str name, cluster, user, ns;
} KubeContext;

typedef struct KubeConfig {
    KubeContext *contexts;
    u32 count;
    Str current; // "" when none is set
} KubeConfig;
bool kube_decode_config(Arena *arena, Str json, KubeConfig *out, Str *error);

// The message of an error reply (a Status object), or the body itself cut, cleaned.
Str kube_error_message(Arena *arena, Str body);
// Text to show: cut at max bytes (KUBE_MAX_TEXT for 0) on a character boundary, control
// characters removed, tabs and line breaks turned into spaces.
Str kube_clean(Arena *arena, Str text, usize max);
// "2024-12-09T10:00:00Z" into seconds since 1970; 0 when it is not that.
i64 kube_parse_time(Str s);
// The value of a label, or NULL.
const Str *kube_label(const KubeLabel *labels, u32 count, Str key);
// Whether every pair of the selector is among the labels. An empty selector selects nothing.
bool kube_selects(const KubeLabel *selector, u32 selector_count, const KubeLabel *labels,
                  u32 label_count);

// --- the cluster ------------------------------------------------------------------------------

typedef struct KubeEntry {
    KubeObject o; // strings in arena
    Arena *arena;
} KubeEntry;

typedef struct KubeCluster {
    Array(KubeEntry *) objects[KUBE_KIND_COUNT]; // each sorted by namespace, then name
    u64 generation;                              // bumped by every change
} KubeCluster;

void kube_cluster_free(KubeCluster *c);
// A new list of a kind replaces every object of that kind.
void kube_cluster_replace(KubeCluster *c, KubeKind kind, const KubeObject *items, u32 count);
// A watch event: an object added, changed or removed. Bookmarks and errors change nothing.
void kube_cluster_apply(KubeCluster *c, KubeKind kind, const KubeWatchEvent *ev);
// The object of a kind with that namespace and name, or NULL.
KubeEntry *kube_cluster_find(KubeCluster *c, KubeKind kind, Str ns, Str name);
// Copies an object into an arena.
void kube_object_copy(Arena *arena, KubeObject *dst, const KubeObject *src);

#endif
