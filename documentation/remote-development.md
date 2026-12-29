# Remote development

Open Remote Project edits a folder on another machine, over ssh, or inside a running container,
from this window. The files stay where they are: they are opened, edited and saved on the far
side, and its language servers answer for them. Terminals open there too, in the folder. Typing
does not wait for the network, since each file is the same shared buffer that
[collaboration](collaboration.md) uses.

![A folder of another machine opened over ssh: a file of it and a terminal there](screenshots/remote-development.png)

The far side runs `wye-host --stdio FOLDER`, started by `ssh` or by `docker exec -i`. Its
standard input and output are the connection: no port is opened on either machine, and nothing
listens on the network. This window starts a relay of its own on `127.0.0.1` and joins it as a
guest, the way File > Join… does; the room and its secret are written to `wye-host` as the first
line of its input, never on a command line.

## Opening one

| Where | What |
| --- | --- |
| File > Open Remote Project…, the palette (`open-remote-project`) | Asks for the folder, then opens it |
| `open-remote-project:TARGET` (scripts, `wye ctl`, a key binding) | Opens TARGET without asking |
| File > Stop Sharing or Leave, the Collab panel's Leave | Closes it: the far side saves what was left unsaved and ends |

The folder is written in one of these forms:

| Target | Means |
| --- | --- |
| `ssh://[user@]host[:port][/path]` | Over ssh. `/srv/app` is from the root, `/~/code/app` from the home folder; no path is the home folder |
| `[user@]host:path` | Over ssh, as `scp` writes it. A relative path is from the home folder |
| `docker://container[/path]` | Inside a running container, by name or id. No path is the container's working directory |

A host can be an alias of `~/.ssh/config`, which is where ports, keys, jump hosts and the like
belong. Names that `ssh` or `docker` could read as options (a leading `-`) are refused.

While it connects, the Collab panel says `connecting to host:path`. Once the far side is there,
the file tree and Cmd+P show its files, the status bar says `opened host:path`, and the panel
says Remote project with the folder. If the connection fails, or ends later, the status bar
gives the last line `ssh` or `docker` wrote, such as `ssh: connect to host devbox port 22:
Connection refused` or `wye-host: command not found`.

## What runs where

| Part | Where |
| --- | --- |
| Files: reading, saving, the list in the tree | The far side (`wye-host`) |
| Language servers: hover, completion, definition, diagnostics | The far side, when `servers` is on and the server is in its `PATH` |
| Terminals (Run > New Terminal) | The far side: `ssh -t host 'cd FOLDER && exec "${SHELL:-sh}" -l'`, or `docker exec -it CONTAINER sh -c ...` |
| Tasks run from the window | The far side, the same way, with `-lc COMMAND` |
| The project's Python interpreter | The far side: `wye-host --python-env FOLDER` answers which it is; tasks then run in its environment. See [Python](python.md#remote-projects) |
| Drawing, the keymap, settings, themes | This window |

## Setting up the far side

1. Build `wye-host` for the far side's system: on Linux, `make release` (or the `release`
   preset) builds `build/release/wye-host`, which needs no graphics library (see
   [Building](building.md) for the rest).
2. Put it where a non-interactive shell finds it: `~/.local/bin` is often not in the `PATH`
   of `ssh host command`. Otherwise give a path in `host_command`, such as `~/bin/wye-host`.
3. ssh must log in without asking: a key loaded in your agent, or one named in
   `~/.ssh/config`. Wye runs `ssh -T -o BatchMode=yes`, so a password prompt fails at once
   instead of hanging, with `Permission denied` in the status bar.
4. For a container, `wye-host` must be inside it (copy it with `docker cp`, or add it to the
   image), built for the container's system and architecture.

## Settings

```jsonc
"remote": {
    "ssh": "ssh",               // the ssh program: a name in the PATH or a path
    "docker": "docker",         // the docker program; "podman" works the same way
    // wye-host on the far side: a name in the PATH of a non-interactive shell there, or a
    // path ("~/bin/wye-host").
    "host_command": "wye-host",
    "servers": true             // language servers run on the far side
}
```

An empty value, or one starting with `-`, keeps the previous one. The errors of `ssh` or
`docker` are written to `logs/remote.log` in the configuration folder.

## Limits

- One remote project per window, and not while a project is shared or joined.
- Files are created, renamed, moved and removed from a terminal, not from the file tree: the
  tree's file commands are refused, as they are for a guest of a shared project.
- Git (the change marks, the git panel, blame), project search, the debugger, the agent and
  data sources work on this machine's folder, not on the remote one.
- Tasks come from this machine's `tasks.json`, run on the far side; their `env` is not passed
  there.
- A connection that drops is not taken up again: open the project again. Unsaved changes are
  saved by `wye-host` on the far side when it ends. A file it cannot save, or one that changed
  on the far side's disk meanwhile, is not written over: its text is kept in the far side's
  configuration folder, where a Wye started there on the folder brings it back (see
  [Collaboration](collaboration.md#a-file-changed-on-disk)). Nothing brings it back to this
  machine.
- ssh cannot ask for a password or a passphrase: use an agent or a key without one.
- No Windows hosts; `docker exec` needs `sh` in the container for terminals.
