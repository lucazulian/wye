# Phase 15: containers

A Containers tab, after ContainerFlow: the Docker containers of the machine drawn as a graph, one
tinted box per Compose project, one card per container with its state, published port, CPU and
memory, and the links between containers coloured by the kind of service they lead to (database,
cache, broker, proxy). The canvas pans and zooms, with a minimap, a legend and levels of detail.
A card opens a detail in the bottom dock (Info, Stats, Env, Config), with the logs and a shell as
terminal tabs, and the actions start, stop, restart, recreate, rebuild and remove.

Docker is reached through its Engine API over its Unix socket with Wye's own HTTP client; logs,
shells and Compose commands run the `docker` program in a terminal tab. The endpoint, the
decoders, the topology and the layout are headless, in `src/docker`; what shows is in
`src/app/containers.c` (the graph tab) and `src/app/container_detail.c` (the detail and the
actions). The analysis, the decisions and the prompt are in
[CONTAINERS_PROMPT.md](CONTAINERS_PROMPT.md).

**State: built.** This document was written before the code, as the plan, and then corrected to
say what was built. The user documentation is
[documentation/containers.md](../documentation/containers.md).

**Exit criterion** (from [CONTAINERS_PROMPT.md](CONTAINERS_PROMPT.md#implementation-prompt)),
item by item:

| Item | State |
| --- | --- |
| With `tests/fake_docker.c` serving 34 containers in 9 projects (the scene of the demo), `make smoke-containers` finds through `docker-state` every project as a box, every container as a card inside its box, and the scenario's links with their kinds | Met: the `box` and `link` lines equal `tests/data/docker/demo.expected` (9 boxes, 31 links), 34 cards, all inside their box |
| `backend` stopped from its context menu, its card seen stopped within 1 s | Met: the script opens the card's menu (`containers-context-menu`), chooses Stop with the keys, and `docker-state` 1 s later shows it exited; `docker_engine_actions_and_events` checks the same at the engine |
| Its logs opened, a line of the scenario found in them | Met: `container-logs` runs `docker logs` (the fake, through a link named `docker`) in a terminal tab, and `wait-for` finds `backend listening on :8080` |
| Remove asked and declined; the container is still there | Met |
| No environment value of the scenario in any file the run wrote, nor on stderr | Met: no file under the run's folder holds `smoke-secret`, stderr is empty |
| `make docker`, with Docker installed: a throwaway Compose project of Postgres, Redis, RabbitMQ, Nginx and two services under `build/docker`, links and stats checked against the real daemon, then taken down | Met on Docker Desktop 29.10 (API 1.57), found through the `desktop-linux` context: 6 links and the stats of all 6 containers |
| The bench draws 200 containers in 20 projects under 8 ms, at the overview's zoom and at 1 | Met: `wye --bench 8 --bench-containers`, release, 2400 x 1600: Metal mean 1.6 ms, max 5.5 ms; OpenGL mean 1.5 ms, max 5.8 ms; no frame over 8 ms |
| A person looks at the tab once on a real machine and compares it with ContainerFlow's demo | Needs a person; screenshots of the scripted scene were looked at by the agent that built it |

## Using it

| Where | What |
| --- | --- |
| View > Containers, the palette, the containers count in the status bar | Open the tab (one per window) |
| Drag on the canvas, the wheel, a trackpad | Pan |
| Cmd (Ctrl elsewhere) with the wheel, `+`, `-`, Cmd+=, Cmd+-, the zoom buttons | Zoom, around the pointer (the keys around the centre) |
| `0`, Cmd+0, the fit button | Fit everything; with a selection, fit the box it is in; with a box chosen, that box |
| A click on a box | Chooses its project for the Compose commands of the menu bar |
| Shift+F10 | The context menu of the selection, from the keyboard |
| Cmd+R | Asks for the list again |
| The lock button | Lock the layout: cards can no longer be dragged |
| A click on a card | Select it and show its detail in the dock; the graph keeps the keyboard |
| A drag on a card (unlocked) | Move it and pin it there |
| Arrows | Select the nearest card in that direction |
| Enter, a double click | The detail; when the detail already shows that container, the logs |
| Typing, Backspace, Escape | Filter by name: cards that do not match are dimmed; Escape clears it |
| A click or drag on the minimap | Move the view there |
| Right button on a card | Start, Stop, Restart, Recreate, Rebuild, Show Logs, Open Shell, Open Port in Browser, Open Compose File, Copy Name, Copy ID, Remove… |
| Right button on a box | Up, Restart, Pull, Down…, Open Compose File, Fit Project, Reset Layout |
| Containers > Choose Projects… | Which projects are shown (the demo's `Projects 9/9`) |

View gets a Containers item, and the menu bar a **Containers** menu with Show Containers,
Choose Projects…, Refresh, Fit, Zoom In, Zoom Out, Lock Layout, Reset Layout, the actions on the
selected card, Detail > Info, Stats, Env, Config, and the Compose commands of the chosen project.
A right click on the canvas gives Fit, Zoom In, Zoom Out, Lock Layout, Reset Layout, Choose
Projects…, Refresh. Every entry is a named action in `k_actions` (`containers-show`,
`containers-fit`, `containers-fit-project`, `containers-zoom-in`, `containers-zoom-out`,
`containers-lock`, `containers-reset-layout`, `containers-choose-projects`,
`containers-refresh`, `containers-left`, `-right`, `-up`, `-down`, `containers-open`,
`containers-erase`, `containers-escape`, `containers-context-menu`, `container-start`,
`container-stop`, `container-restart`, `container-recreate`, `container-rebuild`,
`container-logs`, `container-shell`, `container-open-port`, `container-open-compose-file`,
`container-copy-name`, `container-copy-id`, `container-remove`, `container-info`,
`container-stats`, `container-env`, `container-config`, `compose-up`, `compose-restart`,
`compose-pull`, `compose-down`), and `container-select:NAME` selects a container by name, so the
palette, scripts, extensions and agents reach them too. Default keys are only those of the
`containers` context, inside the tab (arrows, Enter, Backspace, Escape, Cmd+=, Cmd+-, Cmd+0,
Shift+F10, Cmd+R); `+`, `-` and `0` are typed text, taken as zoom keys while the filter is
empty. None is taken from the editor's keymap.

### The tab

What it draws, from the frames of ContainerFlow's demo:

| Element | What it looks like |
| --- | --- |
| Canvas | `graph_background` with a grid of `graph_dot` dots every 24 points |
| Project box | A rounded rectangle in the project's tint (6 % fill, 40 % border); title `PROJECT / ENV` in capitals in the tint, the Compose file name in grey monospace, the count of containers at the right with a cube icon |
| Container card | 200 x 96 points at zoom 1, rounded 10, the state colour as border: the kind's icon in a rounded square, the service name in bold with a state dot, the container name in grey below, the first published port as a monospace pill (`:9020`), `CPU 0.7%` and `MEM 94MB` with a bar each (`meter_cpu`, `meter_memory`) |
| Card states | `container_running` border when running (and healthy); `container_stopped` border and tint while stopped, exited or dead; `container_restarting` while restarting, with the seconds since the restart beside the dot |
| One-off containers | `compose run` containers (`com.docker.compose.oneoff=True`), drawn dimmed |
| Locked cards | A lock in the corner when the `actions` setting does not allow changing them |
| Links | Orthogonal segments from the user's card to the used one, a pill with the label at the middle of the longest segment, coloured by kind |
| Legend | Bottom centre: "Connections", the five kinds with their colour and icon |
| Controls | Bottom left: zoom in, zoom out, fit, lock |
| Minimap | Bottom right, 180 x 120: every card as a rectangle in its state colour, the view as a frame |
| Top right | The projects filter (`Projects 9/9`), the machine's total CPU and memory |
| Status bar item | `31/34 containers` (running over all), shown while the tab is open; a click brings the tab forward |
| Empty state | The endpoint tried, why it was chosen, and the error; on Linux, `permission denied` says the person is not in the `docker` group |

### Detail

A dock tab named `Container: SERVICE`, reused when another card is selected unless it is pinned:

- **Header**: the state dot, the name, the first published port (a link, opened in the browser),
  the state and Docker's status text (which holds the uptime), and the buttons Logs, Recreate,
  Rebuild, Restart, Stop (or Start); the tab's own cross closes it.
  Docker's events for the container (start, stop, die, restart, health) are written here, the
  last few with their time, not mixed into the logs.
- **Info**: image and its id, command, created, Compose project, service and file, networks with
  their addresses, ports, mounts (bind, volume or tmpfs; source, destination, `rw` or `ro`).
- **Stats**: CPU and memory now, against the limits when set (`NanoCpus`, `Memory`), and
  sparklines of the last ten minutes.
- **Env**: names and values. A value whose name matches `mask_env` shows as dots and is revealed
  one at a time by a click, hidden again when the tab loses focus. A password inside a URL
  (`postgres://app:secret@db/app`), whatever the name, is also shown as dots until clicked: the
  demo's `DATABASE_URL` showed that names alone miss the most common secret. Copy copies what is
  shown.
- **Config**: restart policy, limits, health check and its last result, labels; and plain hints:
  no memory limit, no CPU limit, no restart policy, an image tagged `:latest`.

**Show Logs** opens a terminal tab running
`docker logs --follow --timestamps --tail 500 ID`. **Open Shell** opens one running
`docker exec -it ID sh -c 'command -v bash >/dev/null && exec bash || exec sh'`. The terminal
gives colours, scrollback, search and copy.

### Actions

| Action | How | Asks |
| --- | --- | --- |
| Start, Stop, Restart | `POST /containers/{id}/start`, `/stop`, `/restart` | No |
| Remove | `DELETE /containers/{id}`, never with `v=1` | Yes, naming the container and saying that volumes stay |
| Recreate (a service) | `docker compose ... up -d --force-recreate --no-deps SERVICE` in a terminal tab | No; the folder must be trusted |
| Rebuild (a service) | `docker compose ... up -d --build --force-recreate --no-deps SERVICE` | No; trusted folder |
| Up, Restart, Pull (a project) | `docker compose ... up -d`, `restart`, `pull` | No; trusted folder |
| Down (a project) | `docker compose ... down`, never `-v`, never `--rmi` | Yes, naming the project and its containers; trusted folder |

`...` is `-p PROJECT` and one `-f` per file of `com.docker.compose.project.config_files`, run in
`com.docker.compose.project.working_dir`. A Compose command in a folder that is not trusted asks
to trust it first (`config_is_trusted`). An action the `actions` setting forbids is shown
disabled, with the reason, never hidden.

### Settings

`"containers"` in `settings.json`; every key goes into
[settings.example.jsonc](settings.example.jsonc) and `documentation/containers.md`:

```jsonc
"containers": {
    // Where Docker listens: "unix:///path". "" finds it: DOCKER_HOST, the current
    // context, then the usual sockets.
    "host": "",
    // Live CPU and memory on the cards. false: state and ports only.
    "stats": true,
    // How often stats are asked for, 1000 to 30000 (clamped).
    "stats_interval_ms": 2000,
    // Which containers the actions may change: "all", "project" (those whose Compose
    // working directory is inside the open project), "none" (look only).
    "actions": "all",
    // Show stopped and exited containers.
    "show_stopped": true,
    // Environment names whose values are masked, matched without case as substrings.
    "mask_env": ["PASSWORD", "PASSWD", "SECRET", "TOKEN", "KEY", "CREDENTIAL", "AUTH", "PRIVATE"]
}
```

A `host` that is not `unix://` is refused with a message and the previous value kept; an unknown
`actions` value counts as `"none"`.

## Design

### Modules

```
src/net        http.c, spawn.c (moved from src/ai, unchanged)          wye_net    <- wye_os
src/docker     endpoint.c  where Docker listens: settings, DOCKER_HOST, the context, known sockets
               engine.c    requests to the Engine API, queued and polled by the main thread
               model.c     decoders: containers, inspect, stats, events; the machine's state
               topology.c  projects, services, links and their kinds
               layout.c    positions of boxes and cards, routes of links (pure geometry)
                                                                       wye_docker <- wye_net
src/app        containers.c        the graph tab: drawing, pan and zoom, minimap, input
               container_detail.c  the detail in the dock, actions, confirmations
tests          test_docker.c, fake_docker.c (an Engine API on a Unix socket)
fuzz           fuzz_docker.c
```

The dependency graph of AGENTS.md gains two lines: `wye_os <- wye_net <- wye_ai` and
`wye_net <- wye_docker`. `wye_docker` is headless and links no graphics, so the tests, the
fuzzer and later `wye-host` can link it. It is added to the `wye_later` interface target with the
other late modules.

The move of step C0 touches every file that includes `ai/http.h` or `ai/spawn.h` today:
`src/ai/http.c`, `src/ai/spawn.c`, `src/ai/mcp.h`, `src/ai/provider.h`, `src/predict/models.c`,
`src/predict/predict.c`, `tests/test_ai.c`, `tests/test_predict.c` and `fuzz/fuzz_http.c`. The
headers become `net/http.h` and `net/spawn.h`; the code does not change.

### Reaching Docker (`endpoint.c`)

The endpoint is the first that applies:

1. `"containers": {"host": "unix:///path"}` in the settings.
2. `DOCKER_HOST`, when it is `unix://`.
3. The current Docker context: `currentContext` in `$DOCKER_CONFIG/config.json` (else
   `~/.docker/config.json`), then `Endpoints.docker.Host` in
   `~/.docker/contexts/meta/<hex SHA-256 of the context name>/meta.json`. Docker Desktop, Colima
   and OrbStack are usually found this way.
4. The first known socket that exists: `~/.docker/run/docker.sock` (Docker Desktop on macOS),
   `/var/run/docker.sock`, `$XDG_RUNTIME_DIR/docker.sock` (rootless),
   `~/.colima/default/docker.sock`, `~/.orbstack/run/docker.sock`.

The result carries the path and the rule that chose it, for the empty state. `tcp://` and
`ssh://` are refused with a message. Podman's socket is not in the list until `make docker` has
run against it.

After the endpoint, `GET /_ping` then `GET /version`. Every other request goes to `/v1.41/...`
(Docker 20.10, the first with `one-shot` stats); a daemon whose `ApiVersion` is older is refused
with its version in the message.

### Requests (`engine.c`)

| Request | When | For |
| --- | --- | --- |
| `GET /containers/json?all=1` | At open, after every event, and every 10 s as a safety net | Id, names, image, state, status, labels, ports, networks, mounts |
| `GET /containers/{id}/json` | Once per container, and after its events | Env, aliases, health, limits (`Memory`, `NanoCpus`), restart policy, `Tty`, mounts |
| `GET /containers/{id}/stats?stream=false&one-shot=true` | Every `stats_interval_ms`, for running containers whose card is visible or selected | CPU and memory |
| `GET /events?filters={"type":["container"]}` | Open while the tab exists | Start, stop, die, restart, health, destroy: refresh at once, and the flash |
| `POST /containers/{id}/start`, `/stop`, `/restart` | Actions | |
| `DELETE /containers/{id}` | Remove, after confirmation | |

The engine is a queue on the main thread with at most eight requests in flight, each on the HTTP
client's own thread; the main thread reads results with a poll once per loop, as
`src/app/database.c` does with `db_poll`, and nothing waits. Requests carry a serial, so a reply
that arrives after the tab was closed or the list refreshed is dropped. Closing the tab cancels
everything in flight and the events stream: Wye talks to the socket only while the tab exists.

**CPU and memory.** Streaming stats would hold one connection, and so one thread, per
container. Instead the engine keeps the previous sample of each container and computes

```
cpu % = (cpu_total - prev_cpu_total) / (system - prev_system) * online_cpus * 100
memory = usage - inactive_file        (cgroup v2; total_inactive_file on v1)
```

as `docker stats` does. The first sample of a container shows no CPU until the second. The last
ten minutes of both are kept in memory per container, in a ring, for the sparklines; nothing is
written to disk.

**Events.** The stream is silent when nothing happens, so the client's idle timeout (five minutes)
ends it; it is opened again with `since=` the time of the last event received, so no event is
lost. A stream that fails is reopened with a growing delay (1 s up to 30 s), and the tab says the
daemon is not answering meanwhile.

### The model (`model.c`)

Decoders turn each reply into plain structs in an arena: `DockerContainer` (id, names, image,
state, status, labels, ports, networks with aliases and addresses, mounts), `DockerInspect` (env,
health, limits, restart policy, command, created), `DockerStats` (the counters above) and
`DockerEvent` (action, id, time). Every reply is hostile input:

- lengths are bounded (names and labels cut at 256 bytes, at most 4096 containers, 1024 env
  entries, 256 labels per container), control characters removed from what is shown;
- unknown fields are ignored, a missing optional field takes its default;
- a decoder that fails drops the reply and reports a message; it never asserts.

The machine's state is the list of containers with their inspect, stats ring and flash time, keyed
by id, and refreshed by merging each new list into it.

### Compose and topology (`topology.c`)

These labels are all that is read:

| Label | Use |
| --- | --- |
| `com.docker.compose.project` | The box the card goes in |
| `com.docker.compose.service` | The card's title |
| `com.docker.compose.project.working_dir` | Where Compose commands run; trust is checked on it |
| `com.docker.compose.project.config_files` | The file shown in the box's title; Open Compose File |
| `com.docker.compose.depends_on` | Links (`service:condition:restart,...`), when present |
| `com.docker.compose.oneoff` | `True`: a `compose run` container, drawn dimmed |

A box's title is `PROJECT / ENV` when the Compose file name has a suffix
(`docker-compose.prod.yml` gives `PROD`, `compose.staging.yaml` gives `STAGING`), else the project
alone. Containers without the project label go in one box, "Standalone".

**Links.** A link goes from the container that uses to the one used (`backend -> postgres`). For
two containers that share a network, a link exists when any of:

1. The first's `depends_on` label names the second's service.
2. A value of the first's environment names the second as a whole host: its service name, its
   container name or one of its aliases on the shared network (`postgres`, `postgres:5432`,
   `postgres://u@postgres:5432/app`, `redis://redis`), never as part of a longer word
   (`postgres_backup` does not name `postgres`).
3. A proxy routes to it: the second has `traefik.enable=true` or a `traefik.http.routers.*` label
   and the first is a Traefik container; or the second has `VIRTUAL_HOST` in its environment and
   the first is an `nginx-proxy` container. The label is then `upstream`.
4. The first's `wye.links` label lists the second's service, for what the rules miss.

Across projects only rules 2 to 4 apply, through an external network the two share. No shared
network, no link. Links found more than once are kept once, with the first rule's label.

**Kinds.** The kind of a link, its colour, and the icon of the card it leads to come from the
image's last path component without tag or digest, looked up in the static table
`k_service_kinds`:

| Kind | Images | Colour |
| --- | --- | --- |
| Database | postgres, postgis, timescaledb, mysql, mariadb, mongo, clickhouse-server, cockroach, mssql-server, couchdb, cassandra, neo4j, elasticsearch, opensearch | `link_database` |
| Cache | redis, valkey, keydb, dragonfly, memcached | `link_cache` |
| Broker | rabbitmq, kafka, cp-kafka, redpanda, nats, mosquitto, activemq, emqx | `link_broker` |
| Proxy | nginx, nginx-proxy, traefik, caddy, haproxy, envoy (the link starts at the proxy) | `link_proxy` |
| Other | everything else | `link_other` |

A link's label is the target's service name, or `broker`, `upstream` when the rule says so.
Environment values are read in memory to find hosts; only the hosts found are kept, and no value
is written to a log, the session, the layout file or a script's state file.

### Layout (`layout.c`)

Plain arrays in (sizes, links, pins, the pane's aspect), rectangles and segment lists out;
nothing of Docker. Units are points at zoom 1: a card is 200 x 96, a box has 16 of padding and a
title 36 high.

- **Inside a box**: layers by the longest path along links, the users at the top and what they use
  below (proxy, applications, then databases and caches). Cycles are broken by dropping the back
  edges of a depth-first walk. Each layer is ordered by the barycentre of its neighbours above and
  below, four sweeps down and up. Cards without links go in a last row. 48 between cards, 72
  between layers.
- **Boxes**: packed in shelves, tallest first, towards the pane's aspect ratio, 64 apart.
- **Links**: from the bottom of the user's card to the top of the used one in three segments (down,
  across, down), the horizontal one halfway between the layers; when the target is in the same
  layer or above, out of the side and around. Links leaving the same side of a card are spread 12
  apart, parallel horizontal segments in one gap get lanes 6 apart. No avoidance of cards: a link
  may pass behind one, and links are drawn first.
- **Stability**: a box is laid out again only when its set of services changes. The key of a card
  is project and service, not id, so a recreated container keeps its place. A dragged card is
  pinned; pins are saved per project in `<config>/containers/layout.json` (positions only, no
  names of environment values) and Reset Layout forgets them.

### Drawing (`containers.c`)

`TAB_CONTAINERS` is a new kind in `app.h`, beside `TAB_GRID` and `TAB_IMAGE`, with the same
`Tab.zoom`, `pan_x` and `pan_y` as an image. Everything is rectangles and text:

- The dot grid: 2 x 2 rectangles every 24 points, only those visible, none below zoom 0.5.
- Boxes and cards with `gfx_rect_styled` (rounded, bordered); the six box tints cycle by a hash of
  the project name, so a project keeps its colour from run to run.
- Text in three sizes of a font set shared with the UI's atlas (`fontset_new_shared`), chosen by
  the zoom; bars and sparklines as rectangles, as `src/app/ui.c` draws them.
- Links as segments 1.5 points thick (at least a pixel), label pills at the middle of the longest
  segment. No primitive is added: orthogonal lines are thin rectangles.
- **Levels of detail** by zoom: above 0.6 everything; from 0.35 to 0.6 the title, the dot and the
  bars, no small text; below 0.35 cards as tiles in their state colour and boxes with their
  titles, no link labels.
- **Culling**: boxes, cards and segments outside the pane are skipped before anything is drawn.
- **Flash**: an event lights a card's border for 800 ms (green start, red die and stop, amber
  restart); it is the only time the tab asks for frames while nothing moves.
- The drawing goes through `gfx.h` only, so it is the same with Metal and OpenGL; it is checked on
  both (`-DWYE_RENDERER=OPENGL` on macOS).

New theme colours in `THEME_COLORS`, with a value in every built-in theme: `graph_background`,
`graph_dot`, `graph_box0` to `graph_box5`, `link_database`, `link_cache`, `link_broker`,
`link_proxy`, `link_other`, `container_running`, `container_restarting`, `container_stopped`,
`meter_cpu`, `meter_memory`.

Icons: `database.svg` and `lock.svg` are already in `icons/` and are reused. New ones: `container`,
`cache`, `broker`, `proxy`, `worker`, `key`, `server`, `fit`. They are drawn at the zoom's size
with `ui_icon_draw_px`, which keeps four sizes per icon in the atlas.

The card fonts are three sets (13, 11 and 10 points times the zoom) sharing the atlas of the
text's set, resized only when the size in whole pixels changes. Below zoom 0.35 a box's title
uses the interface's font, so it stays readable at the overview.

### Scripts

Two commands in `script_step` (`src/app/main.c`), as `wait-db` and `db-state` are for data
sources:

| Command | Effect |
| --- | --- |
| `wait-docker TEXT` | Waits (up to 20 s) until the containers' state text contains TEXT |
| `docker-state PATH` | Writes that text to a file |

`wait-for` also reads a terminal tab's screen and scrollback now (`terminal_screen_text`), which
is how the smoke test finds a line of `docker logs`.

The state text starts with `endpoint RULE PATH` and `state ready` (or `connecting`, `failed`,
`too-old` with the error), then, sorted, `box TITLE count=N`, `file TITLE NAME`,
`card PROJECT SERVICE NAME STATE x=X y=Y inside` (with `dimmed`, `locked` when they apply) and
`link FROM -> TO KIND LABEL`, so a Makefile can `grep` or `diff` it; then `selected`, `filter`,
`locked`, `zoom`, and for each detail tab `detail NAME view=VIEW` and one
`env NAME VARIABLE masked|password-masked|shown` per variable. It never holds an environment
value.

### Safety

- The Docker socket is root on the machine: nothing talks to it before the tab is opened, and
  every request stops when the tab is closed.
- `actions` limits what can be changed, as ContainerFlow's `ALLOWED_PATHS`.
- Remove and Down ask, naming what goes and saying that volumes stay; neither ever removes
  volumes or images.
- Compose commands build and run what a Compose file says: they need `working_dir` to be trusted.
- Environment values: masked in the Env view, kept only in memory, never logged or saved.
- Every reply of the daemon is decoded by code that fails cleanly, and fuzzed.

## Steps

Each is built, tested and formatted before the next.

| Step | What | Done when |
| --- | --- | --- |
| C0, the move | `src/net`, `wye_net`; `wye_ai` links it; the includes listed above follow | `make test` passes, nothing else changed |
| C1, the model | `endpoint.c`, `model.c`, `topology.c`, `fuzz/fuzz_docker.c`, captured replies in `tests/data/docker/` | Every rule of the endpoint, every decoder, every link rule and kind, with tests |
| C2, the layout | `layout.c`, its inputs from bytes in `fuzz_docker` | The layout's invariants (below) hold in tests and under the fuzzer |
| C3, the engine | `engine.c`, `tests/fake_docker.c` | A stop seen through events within 1 s; a daemon that hangs up; a reply cut in the middle; a version too old |
| C4, the tab | `TAB_CONTAINERS`, `containers.c`, theme colours, icons, `wait-docker`, `docker-state`, `--bench` on 200 containers | The scene draws, pans, zooms; the bench under 8 ms |
| C5, detail and actions | `container_detail.c`, actions, terminal tabs, Compose with trust, confirmations, `actions` setting, menus, `k_actions` | Every action reachable from the menu, the palette and a script |
| C6, checks and documents | `make smoke-containers`, `make docker`, `documentation/containers.md`, keymap, commands and menus, `settings.example.jsonc`, README, this document | The exit criterion above, item by item |

Recipes in AGENTS.md apply: new source files listed by hand in `CMakeLists.txt` and in the map of
`src/app/app.h`; `docker` added to the three fuzz lists (`CMakeLists.txt`, the `fuzz:` target of
the Makefile, the `fuzz` job of `ci.yml`); `smoke-containers` in the Makefile, its `.PHONY` and
top comment, the macOS job of `ci.yml` and the README. The test runner held 512 tests and about
410 were used, so the cap was raised to 1024 in `tests/test_main.c`.

## Verification

- `tests/test_docker.c`, 38 tests (`build/debug/wye_tests docker_`, about 6 s, also under TSan):
  - Endpoint: each rule with a fake home folder and environment, their order, the context's
    folder named by SHA-256, `DOCKER_CONTEXT`, `tcp://` and `ssh://` refused, a missing
    `config.json`.
  - Model: every decoder against the replies in `tests/data/docker/` (a Docker Desktop and a
    Linux list, inspect, cgroup v1 and v2 stats, events, version); the CPU and memory formulas
    against hand-computed values; truncated and malformed replies refused; bounds held; control
    characters removed; `timeNano` read exactly from its digits. The machine: merge, generation,
    the stats ring, events.
  - Topology: titles with and without suffix, Standalone, each link rule and kind, what must not
    link (`postgres_backup`, no shared network, a host inside a word, rule 1 across projects),
    links across projects only through a shared network, `wye.links`; the demo scenario through
    the fake, the engine and the topology equals `demo.expected` byte for byte.
  - Layout: no overlaps, cards inside their boxes, routes axis-aligned and ending on the cards'
    borders, cycles, pins, a kept box, determinism, over the demo, a generated 200-container
    scene and random graphs.
  - Engine against `tests/fake_docker.c` as a child process: list, inspect, stats, events; a stop
    seen within 1 s; the events stream reopened with `since=` and no event lost; the daemon
    hanging up; a reply cut in the middle; an `ApiVersion` too old; at most eight requests in
    flight; nothing before the engine exists and nothing after it is freed.
  - Settings: `config_containers_settings` in `tests/test_workspace.c` (defaults, clamping, a
    refused host, an unknown `actions`).
- `fuzz/fuzz_docker.c`: every decoder, the topology over decoded containers, the layout from
  bytes; 60 s with `build/sanopt/fuzz_docker`, 2.4 million inputs, no failure.
- `make smoke-containers`: the exit criterion's run, with `--hidden`, `--no-session`, `--no-lsp`,
  a throwaway `WYE_CONFIG_DIR` and `DOCKER_HOST` at the fake's socket. Besides the items above it
  checks that the detail shows the Env view and that `DATABASE_URL`'s password is masked.
- `make docker`: as in the table above. `docker_check` finds the endpoint as the editor does.
- `make smoke`, `make smoke-menus`, `make smoke-terminal` and `make smoke-db` pass with the tab's
  code in: it does not disturb the rest.
- `make WERROR=ON` builds without warnings with clang. gcc and the libFuzzer build were not tried
  on this machine; CI runs both.
- Not yet: a person comparing the tab with ContainerFlow; Podman; a Linux daemon reached as a
  user outside the `docker` group (the message is written, not seen).

## Limits

- Only Unix sockets: no `tcp://` (plain or with client certificates), no `ssh://` hosts.
- Docker only: not Kubernetes, not Swarm services. Podman's socket speaks the same API for what is
  used here but is untested, so it is not looked for.
- Links are guesses: a service that reads its database's host from a file or a secret is not
  linked unless `wye.links` says so.
- Links are routed without avoiding cards and may pass behind one.
- Logs go through `docker logs` in a terminal, so there is no filter on stdout or stderr; the
  multiplexed streams of `/logs` and `/exec` are not decoded.
- Stats are polled, for visible or selected cards only, so a container that scrolled out of view
  has a gap in its sparkline. No history beyond ten minutes, nothing on disk, no alerts and no
  notifications.
- `docker` must be on the PATH for logs, shells and Compose commands; the Engine API alone covers
  the graph and start, stop, restart and remove.
- On Linux the person must be allowed to use the socket; Wye says so and does not offer to change
  it.
- Containers are not shared with collaboration guests and not given to agents.
- There is no pinch gesture: the window layer delivers none, so zooming is Cmd (Ctrl) with the
  wheel, the keys and the buttons.
- The legend is left out when the pane is too narrow to hold it between the controls and the
  minimap, and the minimap when the pane is very small.
