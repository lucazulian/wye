# Agent threads: kept, watched, in worktrees, running commands, driven from scripts

This page covers what the agent panel ([ai-agent.md](ai-agent.md)) does with many threads:

- **Threads are kept** on disk and come back when the project is opened again.
- **Threads that need you are marked**: a thread that finished or failed while you looked
  elsewhere stays marked until you see it, and the application icon counts them.
- **A thread can work in a git worktree of its own**, so that several agents change one
  repository at once without seeing each other's files.
- **Agents can run commands**, in a folder you trusted, after your yes or confined by a sandbox,
  and a thread can be put in **plan mode**, where nothing is changed or run.
- **Scripts and other agents drive Wye** through its control socket, with `wye ctl`.

Keys are written for macOS. On Linux, Cmd is Control.

## Threads that are kept

Every thread is written to a file of its own as it changes: its conversation, its name, the
draft in its message box, the messages waiting in its queue, its permission mode, its worktree,
for an external agent the session it opened, and for a thread about a review the review's base
and what became of the agent's proposals ([Review with the agent](review-agent.md)). A thread at work is written at most every two
seconds, and every thread when the project is closed. The files are under the configuration
folder, in `threads/<a hash of the project's folder>/`.

When the project is opened again, the threads that were open come back as tabs, the one that
was shown in front. Messages that were waiting stay held: Enter in an empty box sends them.

- **Wye Agent** goes on where it was: the model is sent the whole conversation from before. A
  tool call that was running when Wye quit is answered as not finished.
- **An external agent** is started when you send the thread its next message. When the agent
  says it can load sessions, it is asked to load the one it had and tells the conversation again
  itself. Otherwise the conversation is shown as it was and a note says that the agent starts a
  new session and does not remember it. The message you send waits in the queue under the field
  while the session loads, and goes once the agent has told the conversation again: it comes
  after it, and is not lost when the agent no longer has the session.

A tab is named by Rename Thread…; without a name it shows the first line of your messages that
has words, skipping blank lines and pasted pictures ("Image" when there are only pictures).

**Closing a thread keeps it.** Threads… (`agent-threads`) lists the open threads, those that
need you first, then the closed ones, the last updated first; choosing one shows it or opens it
again. Delete Thread… removes the shown thread's file, after you say so.

`"ai": { "keep_threads": false }` writes nothing. Run with `--no-session`, or with
`"restore_session": false`, the threads are kept and listed but not opened at the start.

## Threads that need you

A thread is in one of these states, shown on its tab:

| State | Tab | Meaning |
| --- | --- | --- |
| working | a turning ring | a turn is under way |
| asking | a yellow `?` | it waits for your answer: a permission, a command to run |
| done | a dot in the accent color | it finished while you were not looking at it |
| failed | a red dot | its last turn ended in an error, and you have not looked at it |
| idle | nothing | nothing new |

A thread is seen when it is shown in the agent panel while Wye's window is in front. The Dock
icon carries a count of the threads that are asking, done or failed (macOS).

Next Thread Needing You (`agent-next-attention`, Alt+Cmd+A) shows the next thread that asks,
then one that failed or finished. Threads… lists them at the top.

The notifications and the sound of [ai-agent.md](ai-agent.md#notifications) are given for the
same events. `"ai.notify_command"` also runs a command of yours on each of them, for example to
forward it to a phone: a list of words in which `{event}` (`done`, `failed` or `asking`),
`{title}`, `{thread}` (its id) and `{project}` are replaced. It comes only from your own
settings: a project cannot set it.

## A worktree per thread

New Thread in Worktree… (`agent-new-worktree-thread`) asks for a name and starts a thread that
works in a git worktree of its own:

- The worktree is made with `git worktree add` on a new branch `wye/<name>-<four letters>`,
  started from the branch the project has checked out, in a folder under the data folder
  (`worktrees/<hash>/<name>-<letters>`). The thread works in the same folder of it as the
  project is of its repository.
- The thread's tools, an external agent's files, and its commands all see the worktree, not the
  project: what it proposes is in its own files only. Wye Agent follows the worktree's own
  rules file (`AGENTS.md`...; see [ai-agent.md](ai-agent.md#project-rules)): one written in the
  project and not committed is not in the worktree.
- In a folder you trusted, ignored files named in the repository's `.agents/linked` (one path
  per line, relative to the repository's top, `#` for comments) are linked into the worktree,
  for example `.env`, and when the worktree has an executable `.agents/prepare` it is run in a
  terminal in the worktree.
- Open Worktree in New Window (`agent-open-worktree`) starts another Wye on the worktree, where
  its git panel, review and terminals are the worktree's.
- **Closing the thread removes the worktree when nothing in it would be lost**: no unsaved file,
  no change that is not committed (untracked files count), and no commit that is neither on its
  base branch nor pushed. Otherwise it is kept, and the status bar says why. The branch always
  stays. A thread opened again whose worktree was removed works in the project's folder, and its
  conversation says so.

## Commands, permission modes and plan mode

Wye Agent has a sixth tool, `run_command`, and external agents may run commands through Wye's
terminals (`terminal/create`). Neither exists until you trust the project's folder:
Let Agents Run Commands Here… (`agent-trust-folder`) asks once. Trusting a folder also lets its
language servers and setup files run, as elsewhere in Wye.

A command runs with `/bin/sh` in the thread's folder (its worktree, if it has one), with a
temporary folder of its own as `TMPDIR`. It may run for `ai.command_timeout` seconds at most,
and its output (the end of it, when long) goes to the agent and is shown under its line in the
conversation.

**Sandbox.** Where the system has one, a command may write only inside the thread's folder and
its temporary folder: `sandbox-exec` on macOS, Landlock on Linux. On macOS it is also kept off
the network (`"ai.command_network": true` allows it) and cannot write the repository's `.git`.
Reading is not confined. Where there is no sandbox, every command is asked.

Each thread has a **permission mode**, shown at the right under the message box, and chosen
there, with Permission Mode… (`agent-permission-mode`), or set by default with
`"ai.permission_mode"`:

| Mode | What runs |
| --- | --- |
| Ask (`ask`, the default) | Each command waits for your answer: Refuse, Run, or Run and stop asking in this thread. Closing the question refuses |
| Auto (`auto`) | Commands run without asking, in the sandbox |
| Plan (`plan`) | Nothing runs or changes: Wye Agent is offered only the tools that read (no edit, write, deletion or rename), is asked to answer with a plan, and an external agent's terminals are refused |

Plan Mode On/Off (`agent-toggle-plan-mode`, Shift+Tab in the message box) switches between plan
mode and the default. The mode is kept with the thread.

An external agent asks its own permissions as well, with its own options; in ask mode Wye then
asks again before the command runs. Its plan, when it sends one, is shown as a list that each
new plan replaces.

## Driving Wye from scripts: `wye ctl`

Each project window listens on a socket that only you can use (mode 0600, in
`$XDG_RUNTIME_DIR`, else `$TMPDIR`, under `wye-<uid>/`). `wye ctl` talks to the window of the
project that holds the current folder, or the one named with `--project DIR`, `--socket PATH`
or `$WYE_SOCKET`. Every request is what you could do at the keyboard.

| Command | What it does |
| --- | --- |
| `wye ctl threads` | One line per open thread: id, state, agent, branch, title |
| `wye ctl new [--worktree NAME] [--agent NAME] [PROMPT...]` | Opens a thread, prints its id; with a prompt, sends it (once the worktree is made) |
| `wye ctl send ID TEXT...` | Sends a message |
| `wye ctl wait ID [--until STATE] [--timeout SECONDS]` | Waits until the thread no longer works, or reaches STATE; prints the state |
| `wye ctl read ID [--transcript]` | The agent's last answer, or the conversation as Markdown |
| `wye ctl diff ID` | A unified diff of the changes the thread proposed that are still to review |
| `wye ctl answer ID yes\|no` | Answers the thread's question |
| `wye ctl mode ID ask\|auto\|plan` | Sets the thread's permission mode |
| `wye ctl stop ID` | Stops its turn |
| `wye ctl action NAME`, `wye ctl actions` | Runs a named action; lists them |
| `wye ctl query QUERY` | A query of [testing.md](testing.md#queries), such as `agent.state` |
| `wye ctl open PATH[:LINE]` | Opens a file |
| `wye ctl call METHOD [JSON]` | A raw request; prints its JSON result |
| `wye ctl --skill` | Prints a skill file that teaches an agent these commands |

`--json` prints the result as JSON. Exit status: 0 done, 1 Wye refused or the wait timed out, 2
the command line is wrong, 3 no Wye window has that project open.

```sh
id=$(wye ctl new --worktree fix-parser "Fix the off-by-one in src/parser.c")
wye ctl wait "$id" --timeout 900
wye ctl diff "$id" > fix.diff
```

The protocol is JSON-RPC 2.0, one message per line. Methods: `ping`, `actions`, `action.run`
(`name`), `query` (`query`), `file.open` (`path`, `line`), `thread.list`, `thread.new`
(`agent`, `worktree`, `prompt`), `thread.send` (`id`, `text`), `thread.state` (`id`),
`thread.wait` (`id`, `until`, `timeout_ms`), `thread.read` (`id`, `transcript`), `thread.diff`
(`id`), `thread.stop` (`id`), `thread.answer` (`id`, `allow`), `thread.mode` (`id`, `mode`).

The skill (`documentation/skills/wye/SKILL.md`) can be copied where an agent looks for skills,
for example `.claude/skills/wye/` of a project.

`"control_socket": false` turns the socket off. Commands that agents run cannot reach it: the
sandbox keeps them off local sockets on macOS.

## Actions, keys and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `agent-threads` | | Agent > Threads… | List the open and closed threads, open one |
| `agent-next-attention` | Alt+Cmd+A | Agent > Next Thread Needing You | Show the next thread that asks, failed or finished |
| `agent-delete-thread` | | Agent > Delete Thread… | Delete the thread shown, after asking |
| `agent-new-worktree-thread` | | Agent > New Thread in Worktree… | A thread in a git worktree of its own |
| `agent-open-worktree` | | Agent > Open Worktree in New Window | Another Wye on the thread's worktree |
| `agent-permission-mode` | | Agent > Permission Mode… | Ask, Auto or Plan for the thread shown |
| `agent-toggle-plan-mode` | Shift+Tab (in the message box) | Agent > Plan Mode On/Off | Plan mode on or off |
| `agent-trust-folder` | | Agent > Let Agents Run Commands Here… | Trust the project's folder |

The Agent menu also has Agent Panel, New Thread, Rename Thread…, Copy Thread, Close Thread,
Review Agent Changes, Accept All Changes and Reject All Changes. The panel's context menu has
Threads…, Next Thread Needing You, Delete Thread…, New Thread in Worktree…, Permission Mode…
and Plan Mode On/Off.

## Settings

```jsonc
{
    // Let `wye ctl` and agents drive this window through its socket. Default: true
    "control_socket": true,
    "ai": {
        // Write threads to disk and open them again with the session. Default: true
        "keep_threads": true,
        // A command of yours run when a thread finishes, fails or asks; {event}, {title},
        // {thread} and {project} are replaced. Only from your own settings. Default: none
        "notify_command": ["terminal-notifier", "-title", "Wye", "-message", "{title}: {event}"],
        // The permission mode of new threads: "ask", "auto" or "plan"; another value keeps
        // "ask" and says so. Default: "ask"
        "permission_mode": "ask",
        // Confined commands may reach the network (macOS; Linux does not confine it).
        // Default: false
        "command_network": false,
        // Seconds a command may run, 1..600; a value outside is brought into the range.
        // Default: 600
        "command_timeout": 600,
    },
}
```

## Limits

- A thread's file is rewritten whole each time; a very long conversation makes that slower.
  Images in queued messages are not kept. Threads are listed per project: the list does not show
  other projects' threads.
- Threads open again only with the session (`restore_session`, not with `--no-session`).
- The `done` and `failed` marks are cleared only by showing the thread with the window in front.
  The Dock count is macOS only.
- A worktree's files are read when the thread starts and before each message: a file a command
  creates during a turn is not in `list_files` until the next message. A worktree is not made
  again for a thread opened after its worktree was removed. The branch name cannot be chosen
  beyond its first part. There is no review of a worktree in the same window: open it in a new
  one.
- Removing a worktree is refused while one of its files is open with unsaved changes, which
  includes the agent's proposals that nobody accepted or rejected.
- Commands run without a terminal: they cannot be typed into, and one waiting for input waits
  until its time runs out. They end with their turn; nothing they start outlives it.
- On Linux the sandbox does not keep commands off the network or out of `.git`, and needs a
  kernel with Landlock; without it, commands are asked each time and run unconfined. On macOS,
  `sandbox-exec` is deprecated by Apple but still works. Neither confines reading.
- Commands in the sandbox cannot commit in a worktree: its git data is in the main repository,
  outside the folder they may write.
- In ask mode an external agent's command may be asked twice: by the agent, then by Wye.
- `wye ctl` waits for one window: two windows on one project share a socket path, and the second
  has no socket. The socket is not given to terminals as `WYE_SOCKET`.
- The control socket and the worktree commands were checked on macOS only; the Landlock code was
  not run.
