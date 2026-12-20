# Podman

The Podman tab draws the containers Podman runs as a graph, as the
[Containers tab](containers.md) does for Docker: one tinted box per pod and per Compose project,
one card per container, the links between them, live CPU and memory, a detail in the dock, and
logs, shells and Compose commands in a terminal. It is a tab of its own, beside the Containers
tab: both can be open at once, each with its own connection.

Podman serves Docker's API, so everything the Containers page says about the graph, the cards,
the detail, the keys and the actions holds here. This page says what differs: where Podman is
found, pods, and the program run in a terminal.

![The Podman tab: a pod and a Compose project as boxes, the containers of each with their live CPU and memory](screenshots/podman.png)

## Opening it

| Where | What |
| --- | --- |
| View > Podman, Containers > Show Podman, the palette (`podman-show`) | Opens the tab, or brings the open one forward (one per window) |
| The `4/5 Podman` item of the status bar | The same; it appears once the tab has been opened |

The Containers menu, the context menus and the keys act on the tab in front: the Podman tab when
it is the one in front, or the one used last when neither is.

## Where Podman is found

The first rule that applies wins:

1. `"podman": {"host": "unix:///path"}` in the settings.
2. `CONTAINER_HOST`, when it is `unix://`.
3. The first of these sockets that exists: `$XDG_RUNTIME_DIR/podman/podman.sock` (rootless
   Podman on Linux, with `systemctl --user enable --now podman.socket`),
   `/run/podman/podman.sock` (Podman as root).
4. The `podman` program, named by `"podman": {"program": …}` or found on the `PATH`. Wye runs
   `podman machine inspect`: a machine that runs (macOS, Windows) gives its API socket. When
   there is no machine at all, as on Linux without the socket above, Wye starts
   `podman system service --time=0` on a socket in a private folder of `/tmp`, for as long as
   the tab is open; closing the tab ends it.

Only Unix sockets are used: a `tcp://` or `ssh://` host (Podman's usual remote connection) is
refused with a message. A machine that exists but does not run is not started: the tab says so,
and `podman machine start` starts it. When the program cannot be run, the tab says which one it
tried and how to name another.

Podman must serve Docker's API 1.41 or later, as Podman 4 and later do (Podman 6.2 serves
1.44).

## Pods

A container in a pod goes in the pod's box, titled `pod NAME`, unless it is part of a Compose
project: then the project's box wins, as in the Containers tab. A pod's infra container, which
only holds the pod's namespaces, is neither shown nor counted. Wye reads the pods from Podman's
own API (`GET /v4.0.0/libpod/pods/json`) after every list of containers.

The Compose commands of a box (Up, Restart, Pull, Down) are for Compose projects: they are
disabled on a pod's box.

## In a terminal

Logs, shells and Compose commands run `podman` (`podman logs`, `podman exec`,
`podman compose`), with `CONTAINER_HOST` set to the socket the tab uses.

## Settings

```jsonc
{
  "podman": {
    // The podman program; "" for podman on the PATH. From your own settings only, never a
    // project's: it is a program run.
    "program": "",
    // Where Podman listens: "unix:///path". "" finds it: CONTAINER_HOST, the usual sockets,
    // then the podman program. Another scheme is refused and the previous value kept.
    "host": ""
  }
}
```

The tab follows the rest of `"containers"`: `stats`, `stats_interval_ms`, `actions`,
`show_stopped` and `mask_env` (see [Containers](containers.md#settings)).

## Limits

- Only Unix sockets: no `tcp://`, no `ssh://` connection.
- Wye does not start, stop or create Podman machines.
- Pods are boxes only: a pod is not started, stopped or removed as a whole, and its own state
  is not shown.
- Containers in a pod talk over `localhost`, which no link rule reads: they are linked only by
  `wye.links` or by a name in their environment.
- Checked by machine against a scripted Podman (`tests/fake_docker.c` run as `podman`: unit,
  fuzz and application tests), and by hand against Podman 6.2.1 on macOS: the machine's socket
  found through `podman machine inspect`, a pod and a project with Compose labels as boxes, the
  infra container hidden, a link from an environment value, stats, logs, stop and start. Not
  yet against a real Podman: `podman system service` started on Linux, `podman compose`, and a
  stopped machine.
- Containers are not shared with collaboration guests and not given to the agent.
