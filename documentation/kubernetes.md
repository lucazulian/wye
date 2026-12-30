# Kubernetes

The Kubernetes tab draws a cluster as a graph, read only: one tinted box per namespace, one card
per workload (Deployment, StatefulSet, DaemonSet, CronJob, a Job or a Pod that nothing owns),
Service and Ingress, coloured by its health, and the links the API states: from an Ingress to
the Services it routes to, from a Service to the workloads whose pods it selects. A card opens a
detail in the dock with Info, Pods and Events; logs, `kubectl describe` and the object's YAML
open as terminal tabs.

Wye talks to the cluster through `kubectl`: it runs `kubectl proxy` on a Unix socket of its own,
started with `--reject-methods=POST,PUT,PATCH,DELETE`, and lists and watches the objects through
it with its own HTTP client. kubectl does the authentication, so every way it signs in (client
certificates, tokens, `exec` plugins such as `aws eks get-token` or `gke-gcloud-auth-plugin`)
works as it does in a terminal. Nothing talks to the cluster before the tab is opened, and the
proxy stops when the tab is closed.

If the server says a watch is too far behind (HTTP 410), Wye lists that kind of object
again and starts a new watch from the version returned with the list. Other kinds keep
their own watches.

![A Kubernetes cluster as a graph by namespace: Ingress, Services and workloads linked, a Deployment in CrashLoopBackOff selected and its pods in the dock](screenshots/kubernetes.png)

## Opening it

| Where | What |
| --- | --- |
| View > Kubernetes, Kubernetes > Show Kubernetes, the palette (`kube-show`) | Opens the tab, or brings the open one forward (one per project) |
| `kube-context:NAME` (a script, an extension, an agent) | Opens the tab on the context `NAME`, or switches the open tab to it |

## Which cluster

The context is, the first that applies: the one chosen in Kubernetes > Choose Context… (or with
`kube-context:NAME`) since the tab was opened; `"kubernetes": {"context": …}` in the settings;
kubectl's current context (`kubectl config current-context`). The namespace of a context does
not narrow the graph: every namespace the account may list is shown.

kubectl is the program named by `"kubernetes": {"kubectl": …}`, else `kubectl` on the `PATH`.
When it cannot be started, or the proxy ends, or the context is unknown, the tab says why and
tries again a little later.

## The graph

| Element | What it shows |
| --- | --- |
| Box | A namespace, with the number of its cards. A namespace keeps its colour from run to run. `kube-system`, `kube-public` and `kube-node-lease` are hidden unless `system_namespaces` is on |
| Card | The kind's icon, the name with a dot for its health, the kind, and at the bottom the counts: `2/3 ready` and restarts for a workload, `ClusterIP, 1 workload` for a Service, `2/2 services` for an Ingress, the schedule for a CronJob, the phase for a Pod |
| Card border | Green when healthy, amber while it is progressing (fewer pods ready than wanted, a pod pending), red when it fails, with why above the counts (`CrashLoopBackOff`, `ImagePullBackOff`, `selects no pods`, `names a missing service`), grey when idle (scaled to zero, a CronJob between runs) |
| Dimmed card | One the filter does not match |
| Link | From an Ingress to its Services, from a Service to the workloads its selector picks |
| Controls | Bottom left: zoom in, zoom out, fit |
| Top right | The number of namespaces, pods and failing cards, `read only`, and the context as a button that chooses another |

Pods, ReplicaSets and Jobs that something owns are not cards: their counts are on their owner's
card (a Deployment's pods through its ReplicaSets, a CronJob's through its Jobs).

What a card shows depends on the zoom: above 0.6 everything; from 0.35 to 0.6 the title and the
dot; below 0.35 the cards are tiles in their health colour.

The graph follows the cluster as it changes: a scaled Deployment, a pod that restarts, a Service
added show up within a second or two.

## The detail

Selecting a card opens its detail in the dock, or shows it there if it is open; it follows the
selection. At the top: the health, the kind and name, the namespace, the counts and the reason,
and the buttons Logs, Describe and YAML.

| View | What it shows |
| --- | --- |
| Info | Kind, namespace, age, labels, selector; for a workload the pods ready, updated and available; for a Service its type, cluster IP and ports; for an Ingress its routes; for a CronJob its schedule; the images and conditions (a condition that is `False` in amber) |
| Pods | The pods of a workload, or those a Service selects: phase, containers ready, restarts, node, age and why one is not ready |
| Events | The events about the object or one of its pods, the latest first, warnings in amber |

| Button | Runs, in a terminal tab |
| --- | --- |
| Logs | `kubectl logs --follow --tail=500 --all-containers --prefix --timestamps KIND/NAME` (not for a Service, an Ingress or a CronJob) |
| Describe | `kubectl describe KIND/NAME` |
| YAML | `kubectl get -o yaml KIND/NAME` |

Each with `--context` and `-n` of the object, so they answer for the cluster shown.

## Keys and menus

In the graph (the `kubernetes` context of the keymap):

| Key | Action |
| --- | --- |
| Arrows | `kube-left`, `kube-right`, `kube-up`, `kube-down`: the nearest card that way |
| `enter` | `kube-open`: the detail, with the keyboard |
| Typing | Filters the cards by name, kind or image; `backspace` (`kube-erase`) takes a letter back |
| `escape` | `kube-escape`: clears the filter, else the selection |
| `+`, `-`, `0` while nothing is typed; `cmd-=`, `cmd--`, `cmd-0` | Zoom in, zoom out, fit (the selected card's namespace, else everything) |
| `cmd-r` | `kube-refresh`: kubectl started again and everything listed again |
| `cmd-l` | `kube-logs` |

The mouse: a click selects a card (and opens its detail), a drag on the canvas pans, the wheel
scrolls, with `cmd` or `ctrl` it zooms.

The Kubernetes menu: Show Kubernetes, Choose Context…, Refresh; Fit, Zoom In, Zoom Out; Show
Detail, Show Logs, Describe, Show YAML, Copy Name; Detail > Info, Pods, Events. The context menu
of a card: Show Detail, Show Logs, Describe, Show YAML, Copy Name; of the canvas: Fit, Zoom In,
Zoom Out, Choose Context…, Refresh.

## Settings

```jsonc
{
    "kubernetes": {
        // The kubectl program; "" is kubectl on the PATH. Read from your own settings only,
        // never a project's: it is a program Wye runs.
        "kubectl": "",              // default: ""
        // The context to follow; "" is kubectl's current context.
        "context": "",              // default: ""
        // Show kube-system, kube-public and kube-node-lease.
        "system_namespaces": false, // default: false
    },
}
```

## Limits

- Read only: nothing is created, scaled, restarted or deleted, and the proxy refuses every
  method that would. Port forwarding, `exec` into a pod and editing are not there yet.
- kubectl is needed: Wye does not read a kubeconfig or sign in by itself.
- Kinds followed: Namespace, Node, Pod, Deployment, StatefulSet, DaemonSet, ReplicaSet, Job,
  CronJob, Service, Ingress, Event. Custom resources, ConfigMaps, Secrets, volumes and network
  policies are not shown. A kind the account may not list is left out, and the state of the tab
  says so; the rest is shown.
- At most 20000 objects of a kind. No CPU or memory of pods (that needs metrics-server).
- Links come from selectors and Ingress rules only: what a pod calls is not known.
- One cluster at a time, in one tab per project.
- The canvas (pan, zoom, fit) is a copy of the Containers tab's, not shared code.
- Checked against a scripted kubectl (`tests/fake_kube.c`: lists, watches, a list that is too
  old, a forbidden kind, logs) with unit, property, fuzz and application tests and
  `make smoke-kube`; not yet against a real cluster.
