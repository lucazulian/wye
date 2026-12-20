// kube/engine: a Kubernetes cluster followed through kubectl, read only, polled by the main
// thread. Headless.
//
// The engine is made when the Kubernetes tab opens and freed when it closes: nothing talks to the
// cluster before or after. It runs `kubectl config view -o json` for the contexts (kubectl hides
// keys and tokens there), then `kubectl proxy --unix-socket=PATH --context=NAME
// --reject-methods=POST,PUT,PATCH,DELETE` on a socket in a private folder of its own: kubectl does
// every kind of authentication (certificates, tokens, the exec plugins of EKS, GKE and AKS),
// and the proxy itself refuses any request that would change the cluster. The engine then talks
// plain HTTP to that socket.
//
// For each kind of kube/model it lists every object in every namespace, then keeps a watch open
// from the list's resourceVersion (bookmarks on). A watch that ends is opened again from the last
// version seen; an ERROR 410 (the version is too old) lists the kind again. A kind the account may
// not list (403) or the cluster does not have (404) is left empty with its message, the others go
// on. When the proxy dies or stops answering, everything stops and starts again after a growing
// delay (1 s up to 30 s).
#ifndef WYE_KUBE_ENGINE_H
#define WYE_KUBE_ENGINE_H

#include "base/base.h"
#include "kube/model.h"

typedef enum KubeEngineState {
    KUBE_CONFIG,     // kubectl config view on its way
    KUBE_CONNECTING, // the proxy starting, /version on its way
    KUBE_READY,      // the cluster answered: lists and watches
    KUBE_FAILED,     // error says why; retried after a delay
} KubeEngineState;

typedef struct KubeEngineOptions {
    const char *kubectl; // the program; "kubectl", looked up in the PATH, when NULL
    const char *context; // the context to use; NULL or "": kubectl's current context
    // For the tests: the delays before starting again, and how long a watch lasts before the
    // server ends it (it is then opened again).
    u32 retry_min_ms, retry_max_ms;
    u32 watch_seconds;
} KubeEngineOptions;

typedef struct KubeEngine KubeEngine;

// Starts. `wake` is called from other threads when there is something to poll, never after
// kube_engine_free returns. Everything in options is copied.
KubeEngine *kube_engine_new(const KubeEngineOptions *options, void (*wake)(void *user), void *user);
// Stops every request and the proxy, removes its folder, frees everything.
void kube_engine_free(KubeEngine *e);
// Main thread, once per loop: reads what arrived, starts what is due. True when the cluster or
// the state changed.
bool kube_engine_poll(KubeEngine *e, u64 now_ns);
// How long the loop may sleep before something falls due: `ms`, or less.
u32 kube_engine_wait_ms(KubeEngine *e, u32 ms, u64 now_ns);
KubeEngineState kube_engine_state(const KubeEngine *e);
const char *kube_engine_error(const KubeEngine *e); // "" when none
// The contexts of kubectl's configuration, once read; NULL before.
const KubeConfig *kube_engine_config(const KubeEngine *e);
const char *kube_engine_context(const KubeEngine *e);        // the one in use; "" before
const char *kube_engine_server_version(const KubeEngine *e); // "v1.31.2"; "" before
KubeCluster *kube_engine_cluster(KubeEngine *e);
// Why a kind is empty: "" when it was listed, else the API's answer (no permission, not served).
const char *kube_engine_kind_error(const KubeEngine *e, KubeKind kind);
// Whether every kind was listed (or refused) once since the cluster answered.
bool kube_engine_synced(const KubeEngine *e);
// Requests started, for the tests.
u64 kube_engine_requests(const KubeEngine *e);

#endif
