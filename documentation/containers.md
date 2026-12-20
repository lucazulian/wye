# Containers

The Containers tab draws the Docker containers of the machine as a graph: one tinted box per
Compose project, one card per container with its state, its first published port, its CPU and
memory, and the links between containers coloured by the kind of service they lead to
(database, cache, broker, proxy). A card opens a detail in the dock with Info, Stats, Env and
Config, and the logs and a shell open as terminal tabs. Containers can be started, stopped,
restarted, recreated, rebuilt and removed, and Compose projects brought up, restarted, pulled
and taken down.

Wye talks to Docker's Engine API over its Unix socket, with its own HTTP client. Logs, shells
and Compose commands run the `docker` program in a terminal tab, so you see what they do.
Nothing talks to Docker before the tab is opened, and every request stops when it is closed:
the Docker socket gives root on the machine.

![Docker containers as a graph by Compose project: links coloured by the kind of service they lead to, live CPU and memory on each card, a minimap](screenshots/containers.png)

## Opening it

| Where | What |
| --- | --- |
| View > Containers, Containers > Show Containers, the palette (`containers-show`) | Opens the tab, or brings the open one forward (one per window) |
| The container icon on the left of the status bar | The same; it is in the accent color while the tab is in front |
| The `31/34 containers` item of the status bar | The same; it appears once the tab has been opened |

## Where Docker is found

The first rule that applies wins:

1. `"containers": {"host": "unix:///path"}` in the settings.
2. `DOCKER_HOST`, when it is `unix://`.
3. The current Docker context: `currentContext` in `$DOCKER_CONFIG/config.json` (else
   `~/.docker/config.json`), or `DOCKER_CONTEXT`, then `Endpoints.docker.Host` in that
   context's `meta.json`. Docker Desktop, Colima and OrbStack are usually found this way.
4. The first of these sockets that exists: `~/.docker/run/docker.sock` (Docker Desktop on
   macOS), `/var/run/docker.sock`, `$XDG_RUNTIME_DIR/docker.sock` (rootless Docker),
   `~/.colima/default/docker.sock`, `~/.orbstack/run/docker.sock`.

Only Unix sockets are used: a `tcp://` or `ssh://` host is refused with a message. When nothing
answers, the tab says which socket it tried, why that one, and the error. On Linux, "permission
denied" means your user is not allowed to use the socket (usually: not in the `docker` group);
Wye does not change that for you.

The daemon must speak Engine API 1.41 or later (Docker 20.10, 2020).

## The graph

| Element | What it shows |
| --- | --- |
| Box | A Compose project, titled `PROJECT / ENV` when its Compose file has a suffix (`docker-compose.prod.yml` gives `SHOP / PROD`), with the file's name and the number of containers. Containers without Compose labels go in one box, Standalone. A project keeps its colour from run to run |
| Card | The kind's icon, the service name with a dot for its state, the container's name, the first published port (`:9020`), `CPU 0.7%` and `MEM 94MB` with a bar each |
| Card border | Green while running, amber while restarting (with the seconds since the restart), red while stopped, exited or dead. An event (start, stop, die, restart) lights it for a moment |
| Dimmed card | A `docker compose run` container, or one the filter does not match |
| Lock on a card | The `actions` setting does not let you change it |
| Link | From the container that uses to the one used (`backend -> postgres`), with the target's name as its label (`upstream` for a proxy, `broker` for a broker), coloured by the target's kind |
| Legend | Bottom centre: the five kinds and their colours |
| Controls | Bottom left: zoom in, zoom out, fit, lock |
| Minimap | Bottom right: every card in its state colour and the view as a frame; click or drag to move the view |
| Top right | Running over all containers, the machine's total CPU and memory, and Projects 9/9 (Choose Projects…) |

What a card shows depends on the zoom: above 0.6 everything; from 0.35 to 0.6 the title, the
dot and the bars; below 0.35 the cards are tiles in their state colour and the boxes keep their
titles. Only what is in the pane is drawn.

### How links are found

Links are guesses. Two containers that share a network are linked when:

1. the first's `depends_on` (the label Compose writes) names the second's service;
2. a value of the first's environment names the second as a whole host: its service name, its
   container name or an alias on the shared network (`postgres`, `postgres:5432`,
   `postgres://u@postgres:5432/app`), never as part of a longer word (`postgres_backup` does not
   name `postgres`);
3. a proxy routes to it: the second has `traefik.enable=true` or a `traefik.http.routers.*`
   label and the first is Traefik, or the second has `VIRTUAL_HOST` and the first is
   nginx-proxy;
4. the first has a `wye.links` label listing the second's service (comma separated), for what
   the rules miss.

Across projects only rules 2 to 4 apply, through a network the two share. The kind comes from
the image of the target:

| Kind | Images |
| --- | --- |
| Database | postgres, postgis, timescaledb, mysql, mariadb, mongo, clickhouse-server, cockroach, mssql-server, couchdb, cassandra, neo4j, elasticsearch, opensearch |
| Cache | redis, valkey, keydb, dragonfly, memcached |
| Broker | rabbitmq, kafka, cp-kafka, redpanda, nats, mosquitto, activemq, emqx |
| Proxy | nginx, nginx-proxy, traefik, caddy, haproxy, envoy |
| Other | everything else |

### Layout

Inside a box the users are at the top and what they use below; boxes are packed to the shape
of the pane. A box keeps its layout while its set of containers does not change, and a
recreated container keeps its place. Drag a card to move it: it is pinned there, and the pins
are kept per project in `<config>/containers/layout.json` (positions only). Reset Layout forgets
them (those of one box, from the box's menu; all of them otherwise). Lock Layout stops cards
from being dragged.

## Using it

| Where | What |
| --- | --- |
| Drag on the canvas, the wheel, a trackpad | Pan |
| Cmd (Ctrl elsewhere) with the wheel, `+`, `-`, Cmd+= and Cmd+-, the zoom buttons | Zoom around the pointer (the keys: around the centre) |
| `0`, Cmd+0, the fit button | Fit everything; with a card selected, its box; with a box chosen, that box |
| A click on a card | Selects it and shows its detail in the dock; the graph keeps the keyboard |
| A double click, Enter | The detail; when it already shows that container, its logs |
| A click on a box | Chooses its project for the Compose commands |
| Arrows | Select the nearest card in that direction |
| Typing, Backspace, Escape | Filter by service, container name or image: the cards that do not match are dimmed; Escape clears the filter, then the selection |
| Shift+F10 | The menu of the selection, from the keyboard |
| Cmd+R | Ask Docker for the list again |
| Right button on a card | Start, Stop, Restart, Recreate, Rebuild; Show Logs, Open Shell, Open Port in Browser, Open Compose File; Copy Name, Copy ID; Remove… |
| Right button on a box | Up, Restart, Pull, Down…; Open Compose File, Fit Project, Reset Layout |
| Right button on the canvas | Fit, Zoom In, Zoom Out, Lock Layout, Reset Layout; Choose Projects…, Refresh |
| Containers > Choose Projects… | Shows or hides projects, one at a time; Show All Projects |

`+`, `-` and `0` zoom only while nothing is typed in the filter. The menu bar's Containers menu
holds every action below, including the detail's views.

## The detail

A dock tab named `Container: SERVICE` follows the selection; pin it (Pin or Unpin Tab) to keep
one container while you select others. Its header shows the state, the name, the first
published port (click to open it in the browser), the status, and the buttons Logs, Recreate,
Rebuild, Restart and Stop or Start. Docker's events for the container (start, stop, die,
restart, health) are listed under it with their time, not mixed into the logs.

| View | What it shows |
| --- | --- |
| Info | Image and its id, command, created, status, the Compose project, service, files and folder, networks with addresses and aliases, ports, mounts (bind, volume or tmpfs; source, destination, `rw` or `ro`) |
| Stats | Two charts of the last ten minutes, CPU and memory, drawn as in the Performance panel: each titled with its limit (`CPU · limit 100%`, `Memory · no limit`), with the value now, the average and the peak, a bar per reading placed at its time, an empty stretch while there were none (its card out of view), and the scale written on its lines. The scale follows what was seen; the limit's line appears once the readings come near it. A stopped container keeps its last readings, marked `stopped, last reading`. A time axis and how often readings come are under them |
| Env | Names and values. A value whose name matches `mask_env` shows as dots; a click shows it, one at a time, until another click or until the tab loses the keyboard. A password inside a URL (`postgres://app:secret@db/app`) is also shown as dots. Copy copies what is shown |
| Config | Restart policy, memory and CPU limits, health check and its last result, exit code, labels, and hints: no memory limit, no CPU limit, no restart policy, an image tagged `:latest` |

**Show Logs** opens a terminal tab running
`docker logs --follow --timestamps --tail 500 ID`; **Open Shell** one running
`docker exec -it ID sh -c 'command -v bash >/dev/null && exec bash || exec sh'`. The terminal
gives colours, scrollback, search and copy. They need the `docker` program; the graph, start,
stop, restart and remove do not. The terminal gets `DOCKER_HOST` set to the socket the tab uses.

## Actions

| Action | How | Asks |
| --- | --- | --- |
| Start, Stop, Restart | The Engine API | No |
| Remove… | The Engine API, never with its volumes | Yes, naming the container and saying that volumes stay |
| Recreate (a service) | `docker compose ... up -d --force-recreate --no-deps SERVICE` in a terminal tab | No; the folder must be trusted |
| Rebuild (a service) | `docker compose ... up -d --build --force-recreate --no-deps SERVICE` | No; trusted folder |
| Up, Restart, Pull (a project) | `docker compose ... up -d`, `restart`, `pull` | No; trusted folder |
| Down… (a project) | `docker compose ... down`, never `-v`, never `--rmi` | Yes, naming the project and its count, saying that volumes and images stay; trusted folder |

`...` is `-p PROJECT` and one `-f` per Compose file, run in the project's working folder (the
labels Compose writes). A Compose file builds and runs what it says, so a Compose command in a
folder you have not trusted asks to trust it first. An action the `actions` setting forbids is
greyed out in the menus and the status bar says why.

| Action | Default key (in the tab) | Menu | What it does |
| --- | --- | --- | --- |
| `containers-show` | | View > Containers, Containers > Show Containers | Opens the tab |
| `containers-choose-projects` | | Containers > Choose Projects… | Shows or hides projects |
| `containers-refresh` | `cmd-r` | Containers > Refresh | Asks for the list again |
| `containers-fit` | `cmd-0`, `0` | Containers > Fit | Fits everything, or the selection's box |
| `containers-fit-project` | | the box's menu | Fits the chosen project |
| `containers-zoom-in` | `cmd-=`, `cmd-shift-=`, `+`, `=` | Containers > Zoom In | Zooms in |
| `containers-zoom-out` | `cmd--`, `-` | Containers > Zoom Out | Zooms out |
| `containers-lock` | | Containers > Lock Layout | Cards can no longer be dragged, or again |
| `containers-reset-layout` | | Containers > Reset Layout | Forgets pins and kept layouts |
| `containers-left`, `-right`, `-up`, `-down` | arrows | | Selects the nearest card that way |
| `containers-open` | `enter` | | The detail, then the logs |
| `containers-erase` | `backspace` | | Erases a character of the filter |
| `containers-escape` | `escape` | | Clears the filter, then the selection |
| `containers-context-menu` | `shift-f10` | | The menu of the selection |
| `container-start`, `-stop`, `-restart` | | Containers > Start, Stop, Restart | |
| `container-recreate`, `-rebuild` | | Containers > Recreate, Rebuild | Compose, for the service |
| `container-remove` | | Containers > Remove… | Asks, then removes |
| `container-logs`, `container-shell` | | Containers > Show Logs, Open Shell | Terminal tabs |
| `container-open-port` | | Containers > Open Port in Browser | `http://localhost:PORT` |
| `container-open-compose-file` | | Containers > Open Compose File | The first Compose file, when it is on this machine |
| `container-copy-name`, `container-copy-id` | | Containers > Copy Name, Copy ID | |
| `container-info`, `-stats`, `-env`, `-config` | | Containers > Detail > Info… | The detail's views |
| `compose-up`, `compose-restart`, `compose-pull`, `compose-down` | | Containers > Compose Up… | Compose, for the project |
| `container-select:NAME` | | | Selects a container by name and brings it into view (scripts) |

## Settings

```jsonc
"containers": {
    // Where Docker listens: "unix:///path". "" finds it: DOCKER_HOST, the current
    // context, then the usual sockets. A host that is not unix:// is refused and the
    // previous value kept.
    "host": "",
    // Live CPU and memory on the cards. false: state and ports only.
    "stats": true,
    // How often stats are asked for, in milliseconds: 1000 to 30000 (clamped).
    "stats_interval_ms": 2000,
    // Which containers the actions may change: "all", "project" (those whose Compose
    // working directory is inside the open project), "none" (look only). An unknown
    // value counts as "none".
    "actions": "all",
    // Show stopped and exited containers.
    "show_stopped": true,
    // Environment names whose values are masked, matched without case as substrings.
    "mask_env": ["PASSWORD", "PASSWD", "SECRET", "TOKEN", "KEY", "AUTH", "CREDENTIAL", "PRIVATE"]
}
```

## Theme colors

`graph_background`, `graph_dot`, `graph_box0` to `graph_box5` (the project tints),
`link_database`, `link_cache`, `link_broker`, `link_proxy`, `link_other`, `container_running`,
`container_restarting`, `container_stopped`, `meter_cpu`, `meter_memory`. Their values are in
[themes.md](themes.md).

## Privacy and safety

- Environment values stay in memory: they are never written to a log, the session, the layout
  file or a script's state file.
- Stats are kept for ten minutes, in memory, for the cards in view and the selected one. Nothing
  is written to disk and nothing is sent anywhere.
- Every reply of the daemon is checked: lengths are bounded, unknown fields ignored, and names
  and labels cleaned of control characters.

## Limits

- Only Unix sockets: no `tcp://` (plain or with certificates), no `ssh://`.
- Docker only: not Swarm services. Podman has a tab of its own ([Podman](podman.md)), and so
  has Kubernetes ([Kubernetes](kubernetes.md)).
- Links are guesses: a service that reads its database's host from a file or a secret is not
  linked unless `wye.links` says so. Links may pass behind a card.
- Logs go through `docker logs` in a terminal: no filter on stdout or stderr.
- A container that scrolled out of view is not read: its charts have a gap for that time. There
  is no history beyond ten minutes, and no alerts.
- Pinching on a trackpad is not a zoom gesture; use Cmd (Ctrl) with scrolling.
- Containers are not shared with collaboration guests and not given to the agent.
