# Command line

Wye has three programs. `wye` is the editor. `wye-relay` is the server that collaborators
reach each other through, and `wye-host` shares a folder without a window. This page lists
every flag of the three, the environment variables Wye reads, and the script language that
`wye --script` runs.

## `wye`

```
wye [options] [file or folder]
```

| Argument | What opens |
| --- | --- |
| A folder | That folder, as the project |
| A file | The file. The project is the nearest folder above it that holds `.git`, or else the file's own folder. The session of that project is not restored |
| Nothing | The current folder, as the project. Started from the Dock or the Finder (the current folder is `/`), Wye opens with no project |

When more than one path is given, the last one counts. A path that does not exist yet opens
as a new file.

One Wye holds every window. When a Wye is running with the same configuration folder, `wye`
hands its path to it and ends at once, with status 0: a folder that is open comes to the
front, a file opens in the window of its project, anything else opens as
[Projects and files](projects-and-files.md#windows-and-processes) says. `--line` goes with
the path. `wye` with no path, from a folder, hands over that folder.

### Waiting for the file to be closed: `-w`

`wye -w PATH` (or `--wait`) hands the path over in the same way, then waits: it ends when no
window shows the path any more. For a file, that is when its last tab is closed; for a folder,
when the last window on that project is closed. Quitting Wye ends it too. This is what a
program that runs an editor and reads the file back needs:

```sh
export EDITOR="wye -w"     # git commit, crontab -e, less's v...
git config --global core.editor "wye -w"
```

When no Wye is running, `wye -w` starts one, on its own as if from the Dock (with the same
flags but `-w`), and waits on it: that Wye stays open once the file is closed. The command
ends with status 0 once the file is closed or Wye quits, and 1, with a message on standard
error, when the path could not be opened or the Wye it waited on ended without quitting (a
crash).

With `--new-process`, or `"windows": { "single_instance": false }`, there is no Wye to hand the
path to: `wye -w` is then the Wye itself, and ends when it quits.

### Flags

| Flag | Effect |
| --- | --- |
| `--size PT` | Font size in points, 6 to 72. Wins over `font_size` in the settings. `PT` is a number such as `13` or `13.5`: anything else is said and Wye exits with 2 |
| `--wrap` | Soft wrap on, whatever the settings say |
| `--line N` | With a file: put the cursor on line `N`. `N` is a whole number: anything else is said and Wye exits with 2 |
| `--no-session` | Neither restore nor save the session of the project. Nothing unsaved is kept for the next start either, so quitting asks about unsaved changes (see [Hot exit](hot-exit.md)) |
| `--no-lsp` | Start no language servers |
| `--new-window` | Open the path in a window of its own, also when its folder is open already (a second window on that project) |
| `--new-process` | Start a Wye of its own: the path is not handed to the one that runs, and this one takes no paths from later commands |
| `-w`, `--wait` | End only when the path is closed (see above) |
| `--hidden` | Do not show the window. For scripts and screenshots |
| `--script FILE` | Feed input from a script file (see below) |
| `--test FILE` | Run an application test: a script with a header, a controlled clock and checks. Implies `--hidden`; needs `WYE_CONFIG_DIR`. See [Application tests](testing.md) |
| `--screenshot PATH` | Draw the window, save it as a BMP file, and exit. Implies `--no-session` |
| `--host SOCKET` | Share the open file with another `wye` on this machine, over a Unix socket at `SOCKET` |
| `--join SOCKET` | Edit the file that another `wye` shares at `SOCKET` |
| `--diff OLD NEW` | Compare the two files in a tab of their own (see [Compare](compare.md)). The project is the one `NEW` would open, unless a folder is given too; the session is not restored |
| `--demo-peer` | A simulated second person types in the first file (to see collaboration at work) |
| `--bench SECONDS` | Scroll through the file for `SECONDS` (a number, as for `--size`), print frame statistics (the mean, the median, the 95th and 99th percentiles and the longest), exit. Implies `--no-session` and `--no-lsp`. `make bench` runs a set of these and keeps the report (see [Building and running](building.md)) |
| `--bench-type` | With `--bench`: type in the middle of the file instead of scrolling, and report how often highlighting lagged behind |
| `--bench-lsp` | With `--bench`: keep the language servers running |
| `--bench-windows N` | With `--bench`: first open `N` more windows on the project (at most 32) and print when the first window had its first frame and what memory the process held then, and the time and memory each further window took |
| `--bench-record` | With `--bench`: record the window while it runs, with the `record` settings, and say after the report what was recorded (see [Screen recording](recording.md)) |
| `--bench-containers` | With `--bench`: open the Containers tab on a generated scene of 200 containers in 20 projects (no Docker needed) and alternate between the overview and zoom 1 |
| `--continuous` | Redraw on every display refresh, even when nothing changes |
| `--no-vsync` | Do not wait for the display between frames (for measurements). With Metal a hidden window is still held to the display's rate |

Two more forms must be the only arguments:

| Command | Effect |
| --- | --- |
| `wye --version` | Prints `wye VERSION` and exits |
| `wye --write-icon PATH SIZE` | Writes Wye's icon as a PNG of `SIZE` pixels (16 to 2048) and exits. `make app` uses it |
| `wye gdb-adapter` | Runs the debug adapter that drives gdb, on standard input and output, and no window. Wye starts it itself for the `gdb-mi` adapter when `wye-gdb` is not beside it. See [Boards and microcontrollers](embedded.md) |
| `wye ctl [options] COMMAND...` | Drives a running Wye through its control socket: agent threads, actions, queries, files. Exits 0 when done, 1 when Wye refused or a wait timed out, 2 for a wrong command line, 3 when no Wye has the project open. See [Agent threads](agent-threads.md#driving-wye-from-scripts-wye-ctl) |

A run with `--script`, `--test`, `--screenshot`, `--bench`, `--host`, `--join`, `--diff` or
`--demo-peer` is always a Wye of its own, as with `--new-process`.

`--host` and `--join` share one file between two processes on one machine. To share a whole
project over the network, see [Collaboration](collaboration.md).

### Exit status

| Code | When |
| --- | --- |
| 0 | Normal exit; with `-w`, the path was closed or Wye quit |
| 1 | The window or the renderer could not be created, or no usable font was found (set `font` in the settings); with `-w`, the path could not be opened or the Wye waited on ended without quitting |
| 2 | An unknown `--` flag, or a flag missing its value (the usage line is printed); or a malformed script or test |

With `--script` or `--test`, a failed `expect` (or a target that is not on screen) exits with
1, and a malformed script (an unknown command, query or key, a block with no end) with 2. A
test (`--test`) also exits with 2 when it ends without `quit`.

`wye --write-icon` exits with 1 when the file cannot be written.

## `wye-relay`

```
wye-relay [--port N] [--bind ADDRESS] [--port-file FILE]
```

The server through which a host and its guests reach each other. It forwards encrypted bytes
and cannot read them. See [Collaboration](collaboration.md).

| Flag | Effect |
| --- | --- |
| `--port N` | The port to listen on, 0 to 65535. Default 4747. 0 picks a free port |
| `--bind ADDRESS` | The address to listen on. Default: every interface |
| `--port-file FILE` | Write the port it listens on to `FILE` (useful with `--port 0`) |

A password, if you want one, comes from the environment variable `WYE_RELAY_PASSWORD`, never
from the command line. Run it with 1Password so the password is not typed or stored:

```sh
op run --env-file=.env.tpl -- wye-relay --port 4747
```

where `.env.tpl` holds `WYE_RELAY_PASSWORD=op://Company/Wye-Relay/password`.

The relay prints `wye-relay: listening on port N` when it is ready. It stops on `SIGINT` or
`SIGTERM`. `SIGUSR1` hangs up on every connection while keeping the rooms; it is there to
test what happens when a connection is lost.

| Code | When |
| --- | --- |
| 0 | Stopped by a signal |
| 1 | It cannot listen on the port, or cannot write the port file |
| 2 | Wrong arguments, or a port out of range |

## `wye-host`

```
wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] [--read-only] [--no-servers]
         [--invite-file FILE] FOLDER
wye-host --stdio [--name NAME] [--no-servers] FOLDER
wye-host --python-env [--trusted] [--interpreter PATH] FOLDER
```

Shares `FOLDER` without a window, for remote development: guests open, edit and save its
files from their own Wye, and language servers run on the host's machine. It prints the
invitation to give to the guests, then serves until it is stopped.

| Flag | Effect |
| --- | --- |
| `--relay HOST:PORT` | Go through this relay |
| `--listen PORT` | Without `--relay`: run a relay of its own, for this one project, on `PORT` (every interface). Default 0, a free port. The invitation names this machine's address |
| `--name NAME` | The name guests see. Default `host` |
| `--read-only` | Guests can read but not edit |
| `--no-servers` | Start no language servers |
| `--invite-file FILE` | Write the invitation to `FILE` (readable by you only) instead of printing it |
| `--stdio` | The far side of Open Remote Project: read the invitation from the first line of stdin, then talk to the editor's relay over stdin and stdout, and end when they close. Not with `--relay`, `--listen` or `--invite-file`. See [Remote development](remote-development.md) |
| `--python-env` | Share nothing: print which Python `FOLDER` uses as one line of JSON, and end. The editor asks this for a remote project. Not with the flags above. See [Python](python.md#remote-projects) |
| `--trusted` | With `--python-env`: the folder is trusted, so an environment of its own may be the answer |
| `--interpreter PATH` | With `--python-env`: the interpreter to use instead of detecting, as the `python.interpreter` setting |

Whoever has the invitation can join. A relay's password comes from `WYE_RELAY_PASSWORD`, as
for `wye-relay`.

When it stops (`SIGINT` or `SIGTERM`), `wye-host` saves every file that guests changed and
nobody saved, and says how many.

| Code | When |
| --- | --- |
| 0 | Stopped by a signal |
| 1 | The folder cannot be read, the relay address is not `host:port`, it cannot listen, the invitation file cannot be written, or the session ended with an error |
| 2 | Wrong arguments: no folder, an unknown flag, or a port out of range |

## Environment variables

| Variable | Read by | Meaning |
| --- | --- | --- |
| `WYE_CONFIG_DIR` | `wye` | The configuration folder. Default `$XDG_CONFIG_HOME/wye`, else `~/.config/wye`. See [Settings](settings.md) |
| `XDG_CONFIG_HOME` | `wye` | Used for the configuration folder when `WYE_CONFIG_DIR` is not set |
| `WYE_DATA_DIR` | `wye` | Where downloaded programs and other data go. Default `$WYE_CONFIG_DIR/data` when that is set, else `$XDG_DATA_HOME/wye`, else `~/.local/share/wye` |
| `XDG_DATA_HOME` | `wye` | Used for the data folder, and on Linux for the Trash (`$XDG_DATA_HOME/Trash`, else `~/.local/share/Trash`) |
| `HOME` | all | The fallback for the folders above, and the start of file dialogs |
| `WYE_TRASH_DIR` | `wye` | Files moved to the Trash go into this folder instead (used by the checks) |
| `WYE_DEVICES_DIR` | `wye` | A folder that stands for the system's boards (used by the checks): the entries of its `dev` folder are the serial ports, and bootloader drives are looked for in its `volumes` folder |
| `SHELL` | `wye` | The shell of the terminal, when it is an absolute path; else `/bin/sh` |
| `PATH` | `wye` | Where language servers, debug adapters, `git` and other programs are looked up |
| `USER` | `wye` | Your default name in collaboration, and the default user of a data source |
| `WYE_RELAY_PASSWORD` | `wye`, `wye-relay`, `wye-host` | The relay's password |
| `WYE_COLLAB_INVITE_FILE` | `wye` | When sharing, write the invitation to this file instead of the clipboard (used by the checks) |
| `WYE_IGNORE_INSTALLED_SERVERS` | `wye` | When set, language servers found on the `PATH` are ignored and the downloaded ones are used (used by `make servers`) |
| `ANTHROPIC_API_KEY` | `wye` | The model key. `ai.api_key_env` names the variable; the default is `ANTHROPIC_API_KEY`, or `OPENAI_API_KEY` with the `openai`, `openai-compatible` and `ollama` providers. See [AI agent](ai-agent.md) |
| `PGPASSFILE` | `wye` | The PostgreSQL password file. Default `~/.pgpass`. See [Data sources](data-sources.md) |
| `DOCKER_HOST` | `wye` | Where the Containers tab finds Docker, when it is `unix://` and the setting `containers.host` is empty. See [Containers](containers.md) |
| `DOCKER_CONFIG`, `DOCKER_CONTEXT` | `wye` | Where Docker's `config.json` and contexts are, and which context is current, for the Containers tab |
| `CONTAINER_HOST` | `wye` | Where the Podman tab finds Podman, when it is `unix://` and the setting `podman.host` is empty. See [Podman](podman.md) |
| `VIRTUAL_ENV`, `PYENV_ROOT` | `wye` | The Python environment Wye was started in, and pyenv's folder (default `~/.pyenv`), when the project's interpreter is looked for. See [Python](python.md) |
| `SSH_ASKPASS` | `wye` | When set, the program ssh asks a passphrase with during Fetch, Pull and Push; without it ssh is told to ask nothing. See [Git](git.md) |
| `DBUS_SESSION_BUS_ADDRESS` | `wye` | Linux: the bus on which a screen reader is found; else `$XDG_RUNTIME_DIR/bus`. See [Accessibility](accessibility.md) |
| `XDG_RUNTIME_DIR` | `wye` | Where rootless Docker's socket is looked for, and where the control sockets and the socket a second `wye` reaches the first through go (`wye-<uid>/`) |
| `TMPDIR` | `wye` | Where the local model server's socket goes when the data folder's path is too long; where the control sockets and the single instance's socket go when `XDG_RUNTIME_DIR` is not set; where an agent's command gets its own temporary folder |
| `WYE_SOCKET` | `wye ctl` | The control socket to talk to, instead of the one of the project holding the current folder |

Some settings name an environment variable of your choosing: `ai.api_key_env` for the model
key, `voice.api_key_env` for a transcription service, `"password": "$NAME"` in a data source, and values written `"$NAME"` in the environment
of an agent. Wye reads those variables too.

Never put a key in a file. Start Wye with 1Password instead:

```sh
op run --env-file=.env.tpl -- wye .
```

with `.env.tpl` holding a reference, not the key:

```
ANTHROPIC_API_KEY=op://Company/Anthropic/api-key
```

## Scripts (`--script`)

A script drives the editor as a person would: each command becomes the same event a keyboard
or a mouse would send. Scripts are meant for automated checks. Always run them with
`--hidden` and a throwaway configuration folder, so that your own settings and session are not
touched and your keystrokes do not reach the window:

```sh
WYE_CONFIG_DIR=/tmp/wye-check wye --hidden --no-session --no-lsp --script check.script /tmp/project
```

A script is a text file with one command per line. Leading spaces are ignored; empty lines and
lines starting with `#` are comments. A line is at most 1023 characters long. The script runs
one command per frame, and the editor keeps running when the script ends; finish with `quit`.
Scripts also take the checks, mouse targets and `disk-` commands of
[application tests](testing.md#commands): `expect`, `expect-not`, `expect-match`,
`expect-no-match`, `dump`,
`click tab "a.txt"`, `drag text 1:1 to text 2:4` and the others. `advance` and the settling
after each command are a test's only.

| Command | Effect |
| --- | --- |
| `key KEYS [CHAR]` | A key press, written as in the [keymap](keymap.md): `key cmd-shift-p`, `key enter`. The optional `CHAR` is the character the key types with Shift on the keyboard being imitated: `key cmd-shift-7 /` |
| `text TEXT` | Typed text, one event per character. `\n` is Enter and `\t` is Tab |
| `text-file PATH` | Types the first line of a file (for example an invitation) |
| `click X Y [N] [MODS]` | A press and release of the left button at `X`,`Y` (in points), `N` clicks (default 1). `MODS` is a word holding any of `cmd`, `ctrl`, `alt`, `shift`, for example `cmd-shift` |
| `rclick X Y` | A click of the right button (opens a context menu) |
| `drag X1 Y1 X2 Y2 [MODS]` | Press at the first point, move to the second, release |
| `move X Y` | Moves the pointer |
| `scroll X Y DY [DX]` | Scrolls by `DY` points (and `DX` sideways) at `X`,`Y` |
| `menu PATH` | Chooses a menu bar item by its titles: `menu Edit > Lines > Sort Lines`. Fails if the item is disabled |
| `tray-shot PATH` | macOS: saves a picture (BMP) of the icon in the menu bar with its number and its menu open, as the system draws them in its dark appearance, on a plain ground. The icon and the menu show on the screen for a third of a second, in a hidden run too, the menu away from the pointer. Fails elsewhere |
| `tray TITLE` | Chooses the item with that title in the menu of the [icon in the menu bar](menu-bar-icon.md): `tray New Window`. Fails if the menu has none |
| `action NAME` | Runs a named action, as the command palette does. See [Commands and menus](commands-and-menus.md) |
| `wait MS` | Lets `MS` milliseconds pass (refused in a test, which uses `advance`) |
| `wait-for TEXT` | Waits until the active file contains `TEXT`, for 20 seconds at most. `\n` is a line break. On a terminal tab, its screen and scrollback count |
| `wait-file PATH` | Waits until a file exists, for 120 seconds at most, while something outside drives the editor (`make smoke-control`). Refused in a test |
| `wait-debug TEXT` | The same, on the debugger's state as text |
| `wait-db TEXT` | The same, on the state of the Database panel, the active grid and the Output tab |
| `debug-state PATH` | Writes the debugger's state as text to a file |
| `db-state PATH` | Writes the data sources' state as text to a file |
| `wait-docker TEXT` | The same as `wait-for`, on the Containers tab's state: boxes, cards with their state and position, links with their kind, the selection, the detail. It never holds an environment value |
| `docker-state PATH` | Writes that state as text to a file |
| `wait-podman TEXT`, `podman-state PATH` | The same two, on the Podman tab's state |
| `wait-kube TEXT` | The same as `wait-for`, on the Kubernetes tab's state: the engine, boxes, cards, links, the detail |
| `kube-state PATH` | Writes that state as text to a file |
| `wait-lsp TEXT` | The same as `wait-for`, on what the language servers said of the active text: the queries `hover`, `completion`, `lens.lines`, `swatches`, `inline-completion`, `linked-edit` and `status`, each on a line after its name |
| `wait-browser TEXT` | The same as `wait-for`, on the state of the agents' browsers and of the Browser tab (the query `browser`, see [Testing](testing.md)) |
| `browser-state PATH` | Writes that state as text to a file |
| `voice-audio PATH` | A WAV file (8- or 16-bit PCM, 8 to 48 kHz) that stands for the microphone: voice input hears it from its next recording on, a screen recording from its start. A relative path is in the project |
| `wait-voice TEXT` | The same as `wait-for`, on voice input's state as text (`state`, `setup`, `heard`, `text`, `result` lines) |
| `wait-tests TEXT` | The same, on the last test run's summary (the query `tests`) |
| `wait-coverage TEXT` | The same, on the coverage loaded: the queries `coverage.summary` and `coverage.reports`, on two lines |
| `wait-python TEXT` | The same, on what the Python Console's terminal holds (the query `python.console`) |
| `wait-notebook TEXT` | The same, on the state of the notebook in front: four lines, `kernel:`, `cells:`, `outputs:` and `input:`, each with the value of its `notebook.` query (see [Testing](testing.md)) |
| `wait-data TEXT` | The same, on the table of a Python value in the dock (the query `data`) |
| `voice-state PATH` | Writes voice input's state as text to a file |
| `wait-record TEXT` | The same as `wait-for`, on screen recording's state: lines `state` (the query `record`), `finished` (recordings written so far), `file`, `frames`, `dropped`, `error` |
| `record-state PATH` | Writes that state as text to a file |
| `keycast-state PATH` | Writes the keystrokes overlay's state to a file: on or off, each bubble with its text and opacity, and the font in use (see [Keystrokes overlay](keystrokes.md)) |
| `dump-syntax PATH` | Writes the active file's language, how many colored spans it has, and the theme's background color |
| `shot PATH` | Saves a screenshot (BMP) of the next frame once nothing is moving |
| `window N`, `window N COMMAND` | Window `N` comes to the front and takes the commands that follow; with a command, that command runs there. Counted from 1, in the order of the `windows` query |
| `restart-all` | Shuts every project down and opens the set of windows of the session again, as after quitting |
| `quit` | Exits without asking about unsaved files |

Keys in `key` use the same modifiers as the keymap: `cmd` is Command on macOS and Control
elsewhere. The key names a script knows are `left`, `right`, `up`, `down`, `home`, `end`,
`pageup`, `pagedown`, `enter`, `tab`, `backspace`, `delete`, `escape`, `space`, `f1` to `f12`,
and any single character. In `click` and `drag`, `cmd` always means Command.

A script checks with `expect`: the first expectation that fails ends the run with status 1,
after printing the line, the expected and the actual value and the whole state. An unknown
command, a key or action that cannot be read, or a block with no end ends it with status 2.
Other problems are written to standard error and the script goes on: a menu item that does not
exist or is disabled, a `wait-for` whose text never appeared. A check can also compare the
files a script leaves behind, and require standard error to be empty.

A hidden window has a clipboard of its own, inside the process: a script never reads or
replaces what you copied.

## Limits

- Only the last path of several is handed over, and waited for with `-w`.
- `-w` waits for the path, not for this command's own tab: a file that was open before ends
  the wait only when every tab on it is closed, and a file that is open in a second window
  keeps it waiting until that one closes too. At most 8 commands wait at once: a ninth opens
  its path, then ends with status 1 and says that too many are waiting.
- `--host` and `--join` share a single file over a local socket; there is no way to share a
  whole project from the command line of `wye` itself. Use `wye-host`, or File > Share
  Project….
