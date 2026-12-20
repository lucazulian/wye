// kube/topology: the cluster as a graph to draw. Headless.
//
// One box per namespace that has something to show, sorted by name; the system namespaces
// (kube-system, kube-public, kube-node-lease) only when asked. Its cards are the workloads
// (Deployments, StatefulSets, DaemonSets, CronJobs, Jobs no CronJob owns, ReplicaSets no
// Deployment owns, pods no controller owns), the Services and the Ingresses. A pod belongs to the
// workload its controller owner leads to: a ReplicaSet's pods to its Deployment, a Job's to its
// CronJob.
//
// Links are what the API says, not guesses: from an Ingress to each Service its rules name,
// from a Service to each workload whose pod template its selector matches (to a lone pod, by
// its labels).
//
// A card's health:
//   failing  a pod of it waits or ended with a reason of k_failing_reasons (CrashLoopBackOff,
//            ImagePullBackOff, OOMKilled...) or is Failed; a Job that failed; a Service whose
//            selector matches nothing; an Ingress that names a missing Service
//   warning  fewer ready than desired: starting, rolling out, pending
//   idle     nothing wanted: scaled to zero, a suspended CronJob, a finished pod, a Service
//            without a selector
//   ok       the rest
#ifndef WYE_KUBE_TOPOLOGY_H
#define WYE_KUBE_TOPOLOGY_H

#include "base/arena.h"
#include "base/base.h"
#include "kube/model.h"

typedef enum KubeHealth {
    KUBE_HEALTH_OK,
    KUBE_HEALTH_WARNING,
    KUBE_HEALTH_FAILING,
    KUBE_HEALTH_IDLE,
} KubeHealth;
const char *kube_health_name(KubeHealth h); // "ok", "warning", "failing", "idle"

typedef struct KubeCard {
    const KubeEntry *entry; // the workload, Service, Ingress or lone pod
    u32 box;
    KubeHealth health;
    i32 ready, desired; // pods; for a Service, the workloads it reaches
    u32 pods, restarts; // its pods, and their containers' restarts
    Str reason;         // why it fails or waits: the first pod's reason, or a sentence
} KubeCard;

typedef struct KubeLink {
    u32 from, to; // cards: the Ingress or Service, the Service or workload it sends to
} KubeLink;

typedef struct KubeBox {
    Str ns;
    u32 card_count;
} KubeBox;

typedef struct KubeTopology {
    KubeBox *boxes;
    u32 box_count;
    KubeCard *cards; // the cards of each box together, boxes in order
    u32 card_count;
    KubeLink *links;
    u32 link_count;
} KubeTopology;

// The graph of the cluster in the arena. The cards point into the cluster: build it again after
// the cluster changes.
void kube_topology_build(Arena *arena, KubeCluster *c, bool system_namespaces, KubeTopology *out);
// Whether a namespace is one of the system's.
bool kube_system_namespace(Str ns);
// The workload a pod belongs to, as a card would show it: the Deployment of its ReplicaSet, the
// CronJob of its Job, its controller otherwise; the pod itself when nothing owns it.
const KubeEntry *kube_pod_owner(KubeCluster *c, const KubeEntry *pod);
// The pods of a card's object, sorted by name, in the arena: those it owns, or for a Service
// those its selector selects.
u32 kube_card_pods(Arena *arena, KubeCluster *c, const KubeEntry *owner, const KubeEntry ***out);

#endif
