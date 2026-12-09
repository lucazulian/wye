# Containers

How to bring a Docker and Docker Compose view into Wye, after ContainerFlow: a tab that draws the
containers of the machine as a graph, one box per Compose project, one card per container with its
state, ports, CPU and memory, and the links between them coloured by kind (database, cache,
broker, proxy); a minimap, a legend, pan and zoom; a detail view with logs, a shell and the
container's configuration; and the actions start, stop, restart, recreate, rebuild and remove.
This file holds the analysis, the decisions, and the
[prompt](#implementation-prompt) that was handed to a coding agent. It is implemented: what was
built, and where it differs from this plan, is in [phase-15-containers.md](phase-15-containers.md).

Written on 2026-12-09, against the tree of that day. What is said of ContainerFlow comes from its
README and from the frames of its `docs/demo.gif`, not from its code. ContainerFlow is AGPL-3.0:
take the ideas, never the code (it is TypeScript and React anyway).

## Summary

- **A new kind of tab, the container graph** (`TAB_CONTAINERS`), opened from View > Containers,
  the palette or a status bar item. It is the picture in ContainerFlow's demo: a dotted canvas,
  Compose projects as tinted boxes titled `PROJECT / ENV` with their Compose file and count, cards
  inside, orthogonal links with a label on each, a legend at the bottom, zoom buttons at the
  bottom left, a minimap at the bottom right.
- **The detail of a container in the bottom dock**: a header with its name, port, state and the
  actions; Info, Stats, Env and Config views; Logs and Exec as terminal tabs beside it.
- **Docker is reached through its Engine API over its Unix socket**, with Wye's own HTTP client,
  which can already connect to a Unix socket. Logs, shells and Compose commands run the `docker`
  program in a terminal, as Wye already runs `git`. No new library.
- **The links are inferred**, as ContainerFlow does: from Compose's `depends_on`, from environment
  values that name another service on a shared network, from proxy labels, and the kind of a link
  from the image of the service it leads to.
- **The layout is computed headless** (layers, ordering, packing of the projects, routing of the
  links) and tested without a window; what is drawn is only rectangles and text, which the
  renderer already has.
- **Safe by default**: the Docker socket is root on the machine. Nothing talks to Docker before
  the tab is opened, removing and `compose down` ask first, Compose commands run only in a
  trusted folder, environment values that look like secrets are masked and never written
  anywhere.

## What ContainerFlow shows

From the frames of the demo, at 1200 x 673:

| Element | What it looks like |
| --- | --- |
| Canvas | Near-black, a grid of faint dots, pans and zooms freely |
| Project box | A rounded rectangle tinted per project (red, green, blue, violet...) at low alpha, a coloured border; title `NAME / ENV` in capitals in the tint colour, the Compose file name in grey monospace, the container count at the right with a cube icon |
| Container card | About 135 x 85 at the overview's zoom: an icon in a rounded square (gear for workers, bolt for Redis, cylinder for Postgres, key for auth, stack for backend, cube otherwise), the service name in bold with a dot for its state (green running, amber restarting, red stopped), the container name in grey below, the published port in a monospace pill (`:9020`), `CPU 0.7%` and `MEM 94MB` with a bar each (CPU amber, memory violet) |
| Card states | Green border when running and healthy; red border and tint while stopped or after a `die`; amber pulse during a restart, with a small timer (`0s`) next to the dot |
| Links | Orthogonal lines (vertical, horizontal, vertical) between cards, across boxes too; a small pill with the target's name (`postgres`, `redis`, `broker`, `upstream`) on each; coloured blue for databases, orange for caches, violet for brokers, green for proxies |
| Legend | A floating bar at the bottom centre: "Connections", with the four colours and icons |
| Controls | Bottom left: zoom in, zoom out, fit, lock |
| Minimap | Bottom right: every card as a small rectangle in its state colour, the view as a frame, clickable |
| Top bar | Total CPU and memory, the projects filter (`Projects 9/9`), notifications |
| Status bar | `Live`, `31/34 containers`, `34 containers 9 projects` |
| Detail | A panel over the left half: name, `:9470`, `running`, buttons Recreate, Rebuild, Restart, Stop, close; tabs Info, Stats, Env, Config; under them Logs with an Exec button, collapsible |
| Stats | CPU and memory now, the limit and an alert threshold, bars, a history chart (1h, 6h, 24h, 7d) |
| Logs | Timestamped lines; Docker's own events (`[DOCKER] Container start`, `restart`, `stop`, `die`) interleaved in cyan |

The overview at that size shows 34 containers in 9 projects; text on the cards is then a few
pixels high, and the cards read as coloured tiles. Zoomed in, a project fills the screen and
every label reads.

## What Wye has and lacks

Has:

- **HTTP over a Unix socket**: `src/ai/http.c` sends `http://` requests to `HttpRequest.unix_socket`,
  decodes chunked bodies, streams the body to a callback, and is fuzzed (`fuzz_http`). It runs one
  thread per call and gives up after `idle_timeout_ms` (five minutes by default) without data.
- **JSON** in `src/base`, **SHA-256** (Docker names a context's folder by the hash of its name).
- **Processes and terminals**: `src/platform/process.c`, `pty.c`, `src/term`, and the terminal
  dock of `src/app/terminal.c`, which runs tasks and shows their output with colours.
- **A model for a headless client polled by the main thread**: `src/db/db.c` with
  `src/app/database.c`, and for a tab that is not text: `TAB_GRID` (`grid.c`), `TAB_IMAGE` with
  `Tab.zoom`, `pan_x`, `pan_y` (`preview.c`).
- **Drawing**: `gfx_rect`, `gfx_rect_styled` (rounded corners, border), glyphs, images, clipping.
  `src/app/ui.c` already draws sparklines out of rectangles. Icons are SVGs in `icons/`, embedded.
- **Font sets of several sizes** sharing an atlas (`fontset_new_shared`).
- **Folder trust** (`config_is_trusted`), confirmations, context menus, the palette, script
  commands that wait on a state text (`wait-db`, `db-state`).

Lacks:

- A module that knows Docker: where its socket is, what its JSON says, what Compose's labels mean.
- Graph layout and link routing.
- A tab that pans and zooms a scene of many objects, with levels of detail and a minimap.
- **Lines that are not horizontal or vertical.** Not needed: the links are orthogonal, as in
  ContainerFlow, so they are thin rectangles.
- The HTTP client is in `wye_ai`, which sits on `wye_language` and `wye_workspace`; a Docker
  module beside `wye_db` cannot link it without dragging those in. See
  [Decisions](#decisions-open-and-taken).

## Design

### Modules

```
src/net        http.c, spawn.c (moved from src/ai, unchanged)          wye_net    <- wye_os
src/docker     endpoint.c  where Docker listens: DOCKER_HOST, the current context, known sockets
               engine.c    requests to the Engine API, polled by the main thread
               model.c     decoders: containers, inspect, stats, events; the state of the machine
               topology.c  projects, services, links and their kinds
               layout.c    positions of boxes and cards, routes of links (pure geometry)
                                                                       wye_docker <- wye_net
src/app        containers.c  the graph tab: drawing, pan and zoom, minimap, input
               container_detail.c  the detail in the dock, actions, confirmations
tests          test_docker.c, fake_docker.c (an Engine API on a Unix socket)
fuzz           fuzz_docker.c
```

`wye_ai` then links `wye_net`. `wye_docker` stays headless: the tests, the fuzzer and a future
`wye-host` can link it.

### Reaching Docker

The endpoint, first found wins:

1. `"containers": {"host": "unix:///path"}` in the settings.
2. `DOCKER_HOST`, when it is `unix://`.
3. The current Docker context: `currentContext` in `~/.docker/config.json` (or
   `$DOCKER_CONFIG/config.json`), then `Endpoints.docker.Host` in
   `~/.docker/contexts/meta/<sha256 of the name>/meta.json`. This is how Docker Desktop, Colima
   and OrbStack are usually found.
4. Known sockets, the first that exists: `~/.docker/run/docker.sock` (Docker Desktop on macOS),
   `/var/run/docker.sock`, `$XDG_RUNTIME_DIR/docker.sock` (rootless), `~/.colima/default/docker.sock`,
   `~/.orbstack/run/docker.sock`.

`tcp://` and `ssh://` hosts are refused with a message in v1 (see Limits). The path chosen and the
reason are shown in the tab's empty state when nothing answers, with the error of the connection
(`permission denied` on Linux means the person is not in the `docker` group: say so).

Requests go to `/v1.41/...` (Docker 20.10, 2020): old enough for every Docker Desktop, Colima and
OrbStack in use, new enough for `one-shot` stats. `GET /_ping` and `GET /version` first; an older
daemon is refused with its version in the message.

### What is asked of the Engine API

| Request | When | For |
| --- | --- | --- |
| `GET /containers/json?all=1` | At open, after every event, and every 10 s as a safety net | The list: id, names, image, state, status, labels, ports, networks, mounts |
| `GET /containers/{id}/json` | Once per container and after its events | Env, aliases, health, limits (`Memory`, `NanoCpus`), restart policy, `Tty`, mounts |
| `GET /containers/{id}/stats?stream=false&one-shot=true` | Every `stats_interval_ms` for running containers whose card is visible or selected, at most 8 at once | CPU and memory |
| `GET /events?filters={"type":["container"]}` | Kept open while the tab exists | Start, stop, die, restart, health, destroy: refresh at once, and the flash on the card |
| `POST /containers/{id}/start`, `/stop`, `/restart` | Actions | |
| `DELETE /containers/{id}` | Remove, after confirmation | Never `v=1`: volumes stay |

CPU from one-shot samples: the stats stream would hold one connection, so one thread, per
container. Instead Wye keeps the previous sample of each container and computes the CPU share
itself: `(cpu_total - prev_cpu_total) / (system - prev_system) * online_cpus * 100`. Memory is
`usage - inactive_file` (cgroup v2; `total_inactive_file` on v1), as `docker stats` shows it. The
last ten minutes of both are kept in memory per container for the sparklines; nothing is stored on
disk.

The events stream says nothing when nothing happens: with the client's idle timeout it ends after
five minutes of quiet and is opened again with `since=` the time of the last event received, so
none is lost.

### Compose

Compose v2 labels every container it creates; these are all Wye reads:

| Label | Use |
| --- | --- |
| `com.docker.compose.project` | The box the card goes in |
| `com.docker.compose.service` | The card's title |
| `com.docker.compose.project.working_dir` | Where Compose commands run; trust is checked on it |
| `com.docker.compose.project.config_files` | The file shown in the box's title; Open Compose File |
| `com.docker.compose.depends_on` | Links (`service:condition:restart,...`), when present |
| `com.docker.compose.oneoff` | `True`: a `compose run` container, drawn dimmed |

The box's title is `PROJECT / ENV` when the Compose file name has a suffix
(`docker-compose.prod.yml` gives `PROD`), else the project alone. Containers without the
project label go in one box, "Standalone".

Compose commands are not in the Engine API. They run the `docker compose` program in a terminal
tab of the dock, in `working_dir`, with `-p PROJECT` and one `-f` per configuration file, so the
person sees what it does:

| Action | Command |
| --- | --- |
| Recreate (a service) | `docker compose ... up -d --force-recreate --no-deps SERVICE` |
| Rebuild (a service) | `docker compose ... up -d --build --force-recreate --no-deps SERVICE` |
| Up, Restart, Pull (a project) | `up -d`, `restart`, `pull` |
| Down (a project) | `down`, after confirmation; never `-v`, never `--rmi` |

### Links

A link goes from the container that uses to the one that is used (`backend -> postgres`). For each
pair of containers that share a network, a link exists when any of:

1. The `depends_on` label of the first names the service of the second.
2. A value of the first's environment names the second, as a host: its service name, its
   container name or one of its aliases on the shared network, as a whole host (`postgres`,
   `postgres:5432`, `postgres://u@postgres:5432/app`, `redis://redis`), not as a substring of
   another word.
3. A proxy routes to it: the second has `traefik.enable=true` or a `traefik.http.routers.*` label
   and the first is a Traefik container; or the second has `VIRTUAL_HOST` in its environment and
   the first is an `nginx-proxy` container. The label is then `upstream`.
4. A `wye.links` label on the first lists services by name: for what the rules miss.

Across projects only rules 2 to 4 apply, through an external network the two share (the
`nginx-proxy / prod` box of the demo serves the others this way).

The kind of a link, and its colour, come from the image of the container it leads to, its last
path component without tag, in a table (`k_service_kinds`):

| Kind | Images |
| --- | --- |
| Database | postgres, postgis, timescaledb, mysql, mariadb, mongo, clickhouse-server, cockroach, mssql-server, couchdb, cassandra, neo4j, elasticsearch, opensearch |
| Cache | redis, valkey, keydb, dragonfly, memcached |
| Broker | rabbitmq, kafka, cp-kafka, redpanda, nats, mosquitto, activemq, emqx |
| Proxy | nginx, nginx-proxy, traefik, caddy, haproxy, envoy (the link starts at the proxy) |
| Other | everything else: drawn in the theme's neutral link colour |

The same table chooses the card's icon. The label of a link is the target's service name, or
`broker`, `upstream` when the rule says so.

Environment values are read in memory to find hosts and are never kept in the model beyond the
hosts found, written to a log, the session or a state file.

### Layout

Units are points at zoom 1. A card is 200 x 96, a box has 16 of padding and a 36 title.

- **Inside a box**: layers by the longest path along links, the users at the top and what they use
  below (proxy, then applications, then databases and caches), as in the demo. Cycles are broken by
  dropping the back edges of a depth-first walk. Each layer is ordered by the barycentre of its
  neighbours in the layer above and below, four sweeps down and up. Cards without links go in a
  last row. Gaps: 48 between cards, 72 between layers.
- **Boxes**: packed in shelves, tallest first, towards the aspect ratio of the pane, 64 apart.
- **Links**: from the bottom of the user's card to the top of the used one, as three segments
  (down, across, down) with the horizontal one halfway between the layers; when the target is in
  the same layer or above, out of the side and around. Links leaving the same side of a card are
  spread over it 12 apart, and parallel horizontal segments in the same gap get lanes 6 apart. No
  avoidance of cards in v1: a link may pass behind one (it is drawn first).
- **Stability**: the layout of a box is computed again only when its set of services changes. A
  container that is recreated keeps its place (the key is project and service, not id). A card
  dragged by the person is pinned; pinned positions are saved per project in
  `<config>/containers/layout.json` and Reset Layout forgets them.

`layout.c` takes plain arrays (sizes, links, pins) and returns rectangles and segment lists. It
knows nothing of Docker, which keeps it easy to test and fuzz.

### Drawing

Everything is rectangles and text:

- The dot grid: 2 x 2 rects every 24 points, only those visible, and none below zoom 0.5.
- Boxes: `gfx_rect_styled` with the project's tint at 6 % fill and 40 % border; tints cycle
  through six theme colours by a hash of the project name, so a project keeps its colour.
- Cards: rounded 10, the state colour as border; the icon from `icons/`; text in three font sizes
  shared with the UI's atlas, chosen by zoom.
- Links: segments 1.5 points thick (at least one pixel), their label as a pill at the middle of the
  longest segment.
- **Levels of detail**, by the zoom: above 0.6 everything; from 0.35 to 0.6 the title, the dot and
  the bars, no small text; below 0.35 the card as a tile in its state colour and boxes with their
  titles, no link labels. So the overview of the demo stays inside the frame budget.
- **Culling**: boxes, cards and segments outside the pane are skipped before anything else.
- **Flash**: an event on a container lights its border for 800 ms (green start, red die and stop,
  amber restart), the only time the tab asks for frames when nothing moves.
- **Minimap**: 180 x 120 at the bottom right, every card as a rect in its state colour, the view as
  a frame; a click or drag there moves the view.
- **Legend** at the bottom centre, **controls** at the bottom left (zoom in, zoom out, fit, lock),
  **projects filter** and the machine's total CPU and memory at the top right, as in the demo.

New theme colours in `THEME_COLORS`, with a value in every built-in theme: `graph_background`,
`graph_dot`, `graph_box0` to `graph_box5`, `link_database`, `link_cache`, `link_broker`,
`link_proxy`, `link_other`, `container_running`, `container_restarting`, `container_stopped`,
`meter_cpu`, `meter_memory`.

New icons in `icons/`: `container`, `database`, `cache`, `broker`, `proxy`, `worker`, `key`,
`server`, `lock`, `fit`.

### Using it

| Where | What |
| --- | --- |
| View > Containers, the palette, the containers count in the status bar | Open the tab (one per window) |
| Drag on the canvas, scroll | Pan |
| Pinch, Cmd+scroll, `+`, `-`, the buttons | Zoom, around the pointer |
| `0`, the fit button | Fit everything; with a selection, fit its box |
| Click on a card | Select it, open its detail in the dock |
| Drag a card (unlocked) | Move and pin it |
| Arrows | Select the nearest card in that direction |
| Enter, double click | The detail; again: the logs |
| Typing, Escape | Filter by name: cards that do not match are dimmed |
| Right button on a card | Start, Stop, Restart, Recreate, Rebuild, Show Logs, Open Shell, Open Port in Browser, Open Compose File, Copy Name, Copy ID, Remove… |
| Right button on a box | Up, Restart, Pull, Down…, Open Compose File, Fit Project, Reset Layout |
| Containers > Choose Projects… | Which projects are shown (the demo's `Projects 9/9`) |

Every one of these is a named action (`containers-show`, `container-stop`, `containers-fit`...),
in the palette, with menus in a new Containers menu of the bar.

### Detail

A dock tab, `Container: backend`, reused when another card is selected unless pinned:

- **Header**: state dot, name, the first published port (a link), state text, uptime, the action
  buttons.
- **Info**: image and its id, command, created, the Compose project, service and file, networks
  with addresses, ports, mounts (bind, volume or tmpfs; source, destination, `rw`/`ro`).
- **Stats**: CPU and memory now, against the limits when set, sparklines of the last ten minutes.
- **Env**: names and values; a value whose name matches `mask_env` shows as dots, revealed one at a
  time by a click and hidden again when the tab loses focus. Copy copies what is shown.
- **Config**: restart policy, limits, health check and its last result, labels; the hints of
  ContainerFlow as plain lines (no memory limit, no CPU limit, no restart policy, a `:latest`
  image).

**Logs** are a terminal tab running `docker logs --follow --timestamps --tail 500 ID`, and
**Open Shell** a terminal tab running `docker exec -it ID sh -c 'command -v bash >/dev/null && exec
bash || exec sh'`. The terminal already handles colours, scrollback, search and copy. Docker's
events for the container are written in the detail's header, not mixed into the logs.

### Settings

```jsonc
"containers": {
    // Where Docker listens: "unix:///path". "" finds it: DOCKER_HOST, the current
    // context, then the usual sockets.
    "host": "",
    // Live CPU and memory on the cards. false: state and ports only.
    "stats": true,
    // How often stats are asked for, 1000 to 30000.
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

### Safety

- The socket gives root on the machine, so Wye does not touch it until the tab is opened, and
  stops every request when the tab is closed.
- `actions` limits what can be changed, as ContainerFlow's `ALLOWED_PATHS`; a card that cannot be
  changed shows a lock and its actions are disabled, not hidden.
- Remove and Down ask, naming what goes and saying that volumes stay.
- Compose commands build and run what a Compose file says: they need `working_dir` to be a trusted
  folder (`config_is_trusted`), and ask to trust it otherwise.
- Every reply of the daemon is hostile input: lengths bounded, unknown fields ignored, a decoder
  that fails drops the reply with a message, never asserts. Names and labels shown are cut and
  cleaned of control characters.

## Decisions, open and taken

1. **Where the HTTP client goes: taken, A.**
   - A: move `src/ai/http.{c,h}` and `src/ai/spawn.{c,h}` to `src/net`, a target `wye_net` over
     `wye_os`, linked by `wye_ai` and `wye_docker`. A mechanical move; includes and
     `fuzz_http` follow.
   - B: `wye_docker` links `wye_ai`. No move, but a Docker module that depends on the language
     and workspace modules for nothing.
   - C: a second small HTTP/1.1 client in `src/docker`. Duplicated code and a second decoder to
     fuzz.
2. **Logs and shells through the `docker` program: taken for v1.** Terminal tabs give colours,
   scrollback and input for free, and `docker` is installed with every daemon in use. The
   multiplexed stream of `/logs` and `/exec` (eight-byte frame headers) would need its own decoder
   and fuzz target; it is the way to a stdout/stderr filter, later.
3. **Stats: one-shot polling, taken.** One thread per streamed container is too many at 50
   containers; polling the visible ones, eight at a time, is bounded.
4. **Orthogonal links without avoidance: taken for v1.** It is what ContainerFlow draws and needs
   no new primitive. Routing around cards is a later step of `layout.c`.
5. **No history on disk: taken.** ContainerFlow keeps seven days in SQLite; an editor needs the
   last minutes. No alerts, no notifications to outside services.
6. **Open: Podman.** Its socket speaks the same API for what is used here; untested, so not in the
   list of known sockets until `make docker` has run against it.

## Implementation prompt

Everything below is meant to be given to a coding agent as it is.

---

Add a Containers tab to Wye, a code editor in C11: the Docker containers of the machine drawn as
a graph, grouped by Compose project, with live state, CPU and memory, inferred links, actions,
logs and shells. Read first: the ground rules of `docs/PROMPT.md`, the sections above in this
file, `docs/phase-14-data-sources.md` and `docs/DATA_SOURCE_PROMPT.md` (the model for a headless
client and its front end), `docs/phase-8-terminal.md`, and the headers `src/ai/http.h`,
`src/platform/socket.h`, `src/platform/channel.h`, `src/gfx/gfx.h`, `src/gfx/font.h` and
`src/app/app.h`. `src/db/db.c` with `src/app/database.c` is the model for requests polled by the
main thread; `TAB_GRID` in `src/app/grid.c` and `TAB_IMAGE` in `src/app/preview.c` for a tab
that is not text and that pans and zooms; the sparklines of `src/app/ui.c` for meters drawn with
rectangles.

**Rules**

- `src/docker/` is headless and never links graphics; it is tested without a window and without
  Docker, against `tests/fake_docker.c`.
- No new library. Docker's API through Wye's HTTP client; `docker` and `docker compose` as
  programs in terminal tabs.
- Every reply of the daemon is decoded by code that fails cleanly on malformed input, with a fuzz
  target.
- No environment value is written to a log, a file, the session or a script's state file.
- The frame budget holds: 200 containers in 20 projects, at any zoom, under 8 ms.

**Steps**, each one built, tested and formatted before the next:

1. **C0, the move** (decision 1). `src/net` and `wye_net`; `wye_ai` links it; nothing else
   changes. `make test` passes.
2. **C1, the model.** `endpoint.c` (every rule of "Reaching Docker", tested with a fake home
   folder), `model.c` (containers, inspect, stats, events: from captured replies in
   `tests/data/docker/`, and the CPU and memory formulas against hand-computed values),
   `topology.c` (projects, titles, every rule of "Links" and the kind table, with a case for each
   and for what must not link: `postgres_backup` is not `postgres`, no shared network means no
   link), `fuzz/fuzz_docker.c` over the decoders and the topology.
3. **C2, the layout.** `layout.c` with tests: no two cards overlap, no two boxes overlap, every
   card is inside its box, every link starts and ends on its cards' borders, cycles terminate,
   pins are kept, a box whose services did not change keeps its positions. Its inputs from bytes
   in the same fuzz target.
4. **C3, the engine.** `engine.c`: a queue of requests on the main thread, at most eight in
   flight, results by polling, the events stream reopened with `since=`. `tests/fake_docker.c`:
   an Engine API on a Unix socket, reading a scenario (containers, their inspect replies, a stats
   series, events to emit at given times) and changing state on `start`, `stop`, `restart`,
   `DELETE`. Tests: a stop is seen through events within 1 s; a daemon that hangs up; a reply cut
   in the middle; a version too old.
5. **C4, the tab.** `TAB_CONTAINERS`, `src/app/containers.c`: drawing with the levels of detail,
   culling, pan, zoom, fit, minimap, legend, controls, filter, selection by arrows, flash on
   events. Theme colours and icons. Script commands `wait-docker TEXT` and `docker-state PATH`
   in `script_step`, on a state text that lists boxes, cards with their state and position, and
   links with their kind. `--bench` on a generated scene of 200 containers.
6. **C5, detail and actions.** `src/app/container_detail.c`: the dock tab, its views, masking,
   actions through the engine, Logs and Shell as terminal tabs, Compose commands in a terminal tab
   with the trust check, confirmations for Remove and Down, the `actions` setting, the context
   menus, the Containers menu, the actions in `k_actions`.
7. **C6, checks and documents.** `make smoke-containers` (below), `make docker` (below),
   `documentation/containers.md` with its index line, `documentation/keymap.md`,
   `commands-and-menus.md`, `settings.example.jsonc`, the README, and
   `docs/phase-15-containers.md` with its fixed sections.

**Exit criterion**: with `tests/fake_docker.c` serving 34 containers in 9 projects, the scene of
the demo, `make smoke-containers` opens the tab and finds, through `docker-state`, every project
as a box, every container as a card inside its box, and the links of the scenario with their kinds;
stops `backend` from its context menu and sees its card stopped within 1 s; opens its logs and
finds a line of the scenario; asks to remove it and answers no; and leaves no environment value of
the scenario in any file it wrote or on stderr. `make docker`, when Docker is installed, brings
up a throwaway Compose project of Postgres, Redis, RabbitMQ, Nginx and two services under
`build/docker`, checks the links and the stats against the real daemon, and takes it down. The
bench draws 200 containers under 8 ms at the overview's zoom and at 1. A person looks at the tab
once on a real machine and compares it with the demo.

**Before calling it done**: `make format-check`, `make WERROR=ON`, `make test`,
`build/sanopt/fuzz_docker --seconds 60`, `make smoke-containers`, `make smoke` (the tab must not
disturb the rest), `make docker` when Docker is there. Report what ran and what could not.

---

## Limits of the plan

- Only Unix sockets: no `tcp://` (unencrypted, or with client certificates) and no `ssh://` hosts.
- Docker only, not Kubernetes, not Swarm services.
- Links are guesses: a service that reads its database's host from a file or a secret is not
  linked unless `wye.links` says so.
- Logs have no stdout/stderr filter while they go through `docker logs` in a terminal.
- No history beyond ten minutes, no alerts.
- On Linux the person must be allowed to use the socket; Wye does not offer to change that.

## Sources

- ContainerFlow, its README and `docs/demo.gif`: https://github.com/RGJorge/ContainerFlow
- Docker Engine API, version 1.41: https://docs.docker.com/reference/api/engine/version/v1.41/
- `docker stats` and how it computes CPU and memory: https://docs.docker.com/reference/cli/docker/container/stats/
- Docker contexts: https://docs.docker.com/engine/manage-resources/contexts/
- Compose's labels: https://github.com/docker/compose/blob/main/pkg/api/labels.go
