# Agent threads: kept, watched, in worktrees, running commands, plans, delegation, scripts

![Three threads, each in a worktree of its own: one asks before it runs make test](screenshots/agent-threads.png)

This page covers what the agent panel ([ai-agent.md](ai-agent.md)) does with many threads:

- **Threads are kept** on disk and come back when the project is opened again.
- **Threads that need you are marked**: a thread that finished or failed while you looked
  elsewhere stays marked until you see it, and the application icon counts them.
- **A thread can work in a git worktree of its own**, so that several agents change one
  repository at once without seeing each other's files. Its commands can commit on its branch,
  and its work is reviewed, merged or sent as a pull request from the same window.
- **Every thread says which branch it works on**, under its message box and on its tab, also
  when its agent made a worktree by itself.
- **Agents can run commands**, in a folder you trusted, after your yes or confined by a sandbox,
  and a thread can be put in **plan mode**, where nothing is changed or run. Rules of yours let
  some commands run without asking and refuse others.
- **A plan is reviewed before anything changes**: in plan mode Wye Agent writes its plan as a
  document, you comment on its steps, send it back to be revised, and say when to proceed.
- **An agent can delegate** parts of its work to threads of its own, which run at the same time
  and come back with their results.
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

- **Wye Agent** goes on where it was: the model is sent the whole conversation from before,
  or, for a thread that was compacted, its summary and what was said after it
  ([Compacting a long thread](ai-agent.md#compacting-a-long-thread)); the file keeps both the
  summary and every message. A tool call that was running when Wye quit is answered as not
  finished.
- **An external agent** is started when you send the thread its next message. When the agent
  says it can load sessions, it is asked to load the one it had and tells the conversation again
  itself. Otherwise the conversation is shown as it was and a note says that the agent starts a
  new session and does not remember it. The message you send waits in the queue under the field
  while the session loads, and goes once the agent has told the conversation again: it comes
  after it, and is not lost when the agent no longer has the session.

A tab is named by Rename Thread…; without a name it shows the first line of your messages that
has words, skipping blank lines and pasted pictures ("Image" when there are only pictures).

The tabs are in the order the threads were opened. Drag a tab along the strip, or use Move
Thread Left and Move Thread Right (`agent-move-thread-left`, `agent-move-thread-right`), to
change it; the order comes back with the threads when the project is opened again.

**Closing a thread keeps it.** Threads… (`agent-threads`) lists the open threads, those that
need you first, then the closed ones, the last updated first; choosing one shows it or opens it
again. Delete Thread… removes the shown thread's file, after you say so.

The list is also the overview of what every thread is doing. Under each title it says:

| Part | Example | |
| --- | --- | --- |
| State | `asking` | As on the thread's tab (see below) |
| Permission mode | `Auto commands` | As under its message box: `Ask before commands`, `Auto commands`, `Plan`, or `No commands` in a folder not trusted |
| Where it works | `wye/parser-3f2a` | Its worktree's branch, the branch of a worktree its agent made (see [Where a thread works](#where-a-thread-works)), or `project folder` |
| Changes to review | `3 changes to review` | The files whose changes it proposed that are not accepted or rejected yet |
| Last activity | `active 5 min ago` | When something last changed in it: a message, an answer, its mode |
| Agent | `Wye Agent` | Wye Agent or the external agent's name |

A closed thread shows its branch, when it was last active and its agent.

![The list of threads: state, permission mode, branch, changes and activity of each](screenshots/agent-threads-overview.png)

`"ai": { "keep_threads": false }` writes nothing. Run with `--no-session`, or with
`"restore_session": false`, the threads are kept and listed but not opened at the start.

## Searching every thread

Search Threads… (`agent-search-threads`, in the Agent menu and the panel's context menu) looks
for what you type in what was said in every thread of the project: the thread shown first,
then the other open ones in the order of their tabs, then the closed ones, the last updated
first. Within a thread the last message comes first. Each window keeps its own search.
Searching or closing the list in one window leaves the other window's results in place.

Each result is a message: the line that holds what was typed, who said it (`You` or `Agent`),
and under it the thread's title and when it was said. A long line is cut around the match.
Choosing a result shows its thread, opening it again when it was closed, scrolled to that
message, with the find bar on what was typed so that its matches are marked
([Finding text in the conversation](ai-agent.md#finding-text-in-the-conversation)). Escape
leaves everything as it was.

What is typed is looked for as it is, whatever the case of its letters: it is not a pattern,
and its words are not looked for one by one. Only messages are searched, yours and the
agent's answers, as they were written: tool calls, what they produced, thoughts and errors
are not. A message is listed once however many times it holds the text, and the list stops at
200 results.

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
icon carries a count of the threads that are asking, done or failed (macOS). So does the
[icon in the menu bar](menu-bar-icon.md), whose menu lists every thread that is not idle, of
every open project, and shows the one chosen.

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
- Open Worktree in New Window (`agent-open-worktree`) opens a window of this Wye on the
  worktree, where its git panel, review and terminals are the worktree's. A worktree that
  already has a window gets it brought to the front. It also opens a worktree the thread's
  agent made by itself (see [Where a thread works](#where-a-thread-works)).
- **Its commands can commit** on its branch, also confined by the sandbox (see
  [Commands](#commands-permission-modes-and-plan-mode)).
- Review Thread's Branch (`agent-review-worktree`) opens the review of its branch since the
  branch it started from, in this window: the same review as for any branch
  ([Review](review.md)), with comments and the agent to talk to. What the agent left in the
  worktree without committing is committed first, with the thread's title as the message.
- Take Thread's Work… (`agent-take-work`) commits what was left the same way, then asks what to
  do with the branch:

  | Choice | What happens |
  | --- | --- |
  | Merge into the Project's Branch | `git merge --no-ff`: a merge commit on the branch the project has checked out |
  | Squash into the Project's Branch | `git merge --squash`: its changes staged there, to commit from the git panel |
  | Push and Open a Pull Request | `git push -u origin BRANCH` in a terminal, where git can ask for what it needs, then the hosting service's page that opens a pull request of the branch into the one it started from (GitHub and GitHub Enterprise: `origin` has to name a repository there) |

  A merge that stops on conflicts leaves them for you, as git does; the status bar says so.
  Both refuse while the thread's proposals are open in the editor: accept or reject them, and
  save, first.
- The commits and merges Wye makes for a thread run no git hooks and no file system monitor
  (`core.hooksPath` and `core.fsmonitor` are turned off for them): a hook could be a file the
  agent wrote, as with a `core.hooksPath` inside the project.
- **Closing the thread removes the worktree when nothing in it would be lost**: no unsaved file,
  no change that is not committed (untracked files count), and no commit that is neither on its
  base branch nor pushed. Otherwise it is kept, and the status bar says why. The branch always
  stays. A thread opened again whose worktree was removed works in the project's folder, and its
  conversation says so.

## Where a thread works

Under the message box, left of the permission mode, the thread shown says on which branch it
works:

| It works in | The control shows | Its tip says |
| --- | --- | --- |
| The project's folder | The branch the project has checked out, dim | `On main, in the project's folder` |
| Its own worktree | Its worktree's branch, in the accent color | `On wye/parser-3f2a, in its worktree: /path/of/the/worktree` |
| A worktree its agent made | That worktree's branch, in the accent color | `On screen-recording, in a worktree its agent made: .claude/worktrees/screen-recording` |

In a project that is not a git repository the control is not shown for a thread in the
project's folder. A click on it opens the worktree in a new window, as Open Worktree in New
Window (`agent-open-worktree`) does. The tab of every thread says the same when the pointer is
on it, after the thread's whole title: `Fix the parser · On wye/parser-3f2a, in its worktree:
...`. The list of threads and `wye ctl threads` give the same branch.

**A worktree the agent made by itself.** An agent can make a worktree of the repository with
its own commands and work there: Claude Code does, in `.claude/worktrees/NAME`. Wye did not make
it, but sees it from the files the agent reads and writes, and from the commands it runs itself
(Claude Code's Bash). When the agent is at a file inside another worktree of the project's
repository than the thread's own folder, the thread is said to work there, on the branch checked
out there; when it is back at a file of the thread's own folder, it no longer is. A command is
at the last folder its words name with `cd DIR`, `pushd DIR` or `git -C DIR`, a relative one
taken from the project's folder: `git worktree add .claude/worktrees/x -b x && cd
.claude/worktrees/x && make test` is in that worktree, and `cd ../.. && git status` from there
is back in the project's folder. A command that names no folder changes nothing. What is
checked out there is read again at each file and command, and when the project is opened
again. Wye reads git's own files for this (the worktree's `.git` file, its
`commondir` and `HEAD`) and runs no git. A detached worktree shows the first seven digits of its
commit. Open Worktree in New Window opens that worktree; Review Thread's Branch and Take Thread's
Work… stay for the worktrees Wye made.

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
its temporary folder: `sandbox-exec` on macOS, Landlock on Linux. It is also kept off the
network (`"ai.command_network": true` allows it): wholly on macOS, and on Linux from 6.7
(Landlock's ABI 4) for TCP, so no connection is made and no port bound. On macOS it cannot
write the repository's `.git`. Reading is not confined. Where there is no sandbox, every command
is asked.

**Committing in a worktree.** A thread in a worktree may commit on its own branch from its
commands, so the agent can keep its work in commits as it goes. The sandbox opens what a commit
needs of the repository's git data, and nothing else: its objects, the worktree's own index and
`HEAD`, the branch's ref and its log, and the lock git takes on `packed-refs` (macOS). The
repository's configuration and hooks, its other branches, `packed-refs` itself, and the files
that say where the repository is (the worktree's `.git` file, its `commondir`, `gitdir` and
`config.worktree`) stay closed, so that a command cannot make a later git run code of its
choosing. Git's upkeep after a commit (`maintenance.auto`, `gc.auto`) is turned off for these
commands, as it writes elsewhere.

**Rules for commands.** Your settings can let some commands run without asking, and refuse
others in every mode:

- `"ai.allowed_commands"`: in ask mode, a command runs without asking when it is one simple
  command whose first words are those of a rule: `"make test"` takes `make test` and
  `make test -j4`, not `make testing`, nor anything with `;`, `&`, `|`, `<`, `>`, `$`, a quote or
  a backquote in it, nor one that starts by setting a variable (`CC=x make test`).
- `"ai.denied_commands"`: a command is refused, also in auto mode, when the words of a rule
  appear one after the other in any of the commands it holds, quoted or not: `"git push"`
  refuses `git push`, `cd a && git push origin main`, `sh -c 'git push'` and even
  `echo git push`, but not `git status; push`. The agent is told it was refused by your rules.
- When a command is asked, the question also offers to always run commands that start as this
  one does in this project: its program, and its second word when that is a subcommand
  (`make test`, `git status`, `cargo build`), not an option or a path. That rule is written to
  `command_rules.json` in the configuration folder, under the project's folder: never in the
  project, which an agent can write. It applies to every thread of the project, Wye Agent's and
  external agents' alike.

Rules spare questions and stop the usual mistakes; they are not a boundary an agent cannot get
around (`git -C . push` is not `git push`). The sandbox is.

Each thread has a **permission mode**, shown at the right under the message box, and chosen
there, with Permission Mode… (`agent-permission-mode`), or set by default with
`"ai.permission_mode"`:

| Mode | What runs |
| --- | --- |
| Ask (`ask`, the default) | Each command waits for your answer: Refuse, Run, or Run and stop asking in this thread. Closing the question refuses |
| Auto (`auto`) | Commands run without asking, in the sandbox |
| Plan (`plan`) | Nothing runs or changes: Wye Agent is offered only the tools that read (no edit, write, deletion or rename; of the web and the browser, `web_search`, `web_fetch`, `browser_open`, `browser_snapshot`, `browser_scroll`, `browser_back`, `browser_wait`, `browser_screenshot`, `browser_console` and `browser_pages`), is asked to answer with a plan, and an external agent's terminals are refused |

Plan Mode On/Off (`agent-toggle-plan-mode`, Shift+Tab in the message box) switches between plan
mode and the default. The mode is kept with the thread.

An external agent asks its own permissions as well, with its own options; in ask mode Wye then
asks again before the command runs. Its plan, when it sends one, is shown as a list that each
new plan replaces.

## Plans to review

In plan mode ([above](#commands-permission-modes-and-plan-mode)) Wye Agent has one more tool,
`write_plan`, and is asked to use it: the plan is written as a Markdown document for you to
review, not as an answer that scrolls away. It shows as a card under the call that wrote it:

![A plan in the agent panel, with a comment on its first step](screenshots/agent-plan.png)

- **Steps.** Each line that starts a numbered item at the left margin (`1. Rename parse`) or a
  heading (`## Tests`) begins a step, outside code blocks. Under each step the card has
  **Comment**, at its end **Comment on the plan**.
- **Comments.** A comment is asked for in a field and shown under its step, as a quote with
  **Remove**. Comments are kept with the thread until they are sent.
- **Revise** (shown once there is a comment) sends the comments back: the agent writes the plan
  again with `write_plan`, as version 2, 3... The thread stays in plan mode. A comment whose step
  begins the same way in the new version stays under it; one on a step that is gone is listed as
  on an earlier version.
- **Proceed** approves the plan: the thread leaves plan mode for the default mode
  (`ai.permission_mode`, or ask when that is plan), and the agent is told to carry the plan out,
  with the comments not sent yet. The card then says "approved" and takes no more comments.
- **Proceed in threads** does the same, and asks the agent to give the steps that do not depend
  on one another to delegated threads (see below), all at once. It is there only where the
  thread can delegate.
- **Open as a document** opens the plan in a tab of its own, read as Markdown, so that a Mermaid
  diagram in it is drawn. The tab is read-only: comments are written in the panel.

The plan, its version and the comments not sent are kept in the thread's file and come back
with it. External agents send their own plans, which stay a list in the conversation.

## Delegated threads

Wye Agent has a tool `delegate` that gives a task to a thread of its own. Two or more delegate
calls in one answer run at the same time, so an agent can split work whose parts do not depend
on one another and wait for all of them. The thread that asked waits for each result: the
delegated thread's last answer, the files whose changes it proposed, and its worktree's branch
when it has one.

![A thread that delegated two tasks, and the two threads it opened](screenshots/agent-delegate.png)

- A delegated thread is a thread like the others: a tab of the panel, its name the title the
  agent gave and an arrow before it (`↳ Parser`), with its own conversation and changes to
  review. Its questions are asked to you as any thread's are.
- It talks to Wye Agent with the model of the thread that asked.
- Its permission mode is the one the agent asked for, but never more permissive than the asking
  thread's: plan, then ask, then auto. A thread in plan mode delegates threads in plan mode,
  which read the project for it at the same time.
- With `worktree`, the thread works in a git worktree of its own, as one made by New Thread in
  Worktree… is: parallel threads then do not change the same files. Not in plan mode, which
  changes nothing of the repository.
- A delegated thread cannot delegate in turn: one level only.
- At most `ai.max_delegates` delegated threads of one thread are at work at once (default 4, up
  to 8); 0 takes the tool away. The Ask and Minimal profiles do not offer it.
- Stopping the thread that asked stops the turns of the threads it is waiting for. Closing a
  delegated thread answers the call as not finished, and so does stopping it.

## Driving Wye from scripts: `wye ctl`

Each open project listens on a socket that only you can use (mode 0600, in
`$XDG_RUNTIME_DIR`, else `$TMPDIR`, under `wye-<uid>/`). `wye ctl` talks to the project
that holds the current folder, or the one named with `--project DIR`, `--socket PATH`
or `$WYE_SOCKET`. Every request is what you could do at the keyboard. A project with several
windows has one socket: its threads are the same in all of them, and a request that acts in
a window (an action, a file opened) acts in the one used last.

| Command | What it does |
| --- | --- |
| `wye ctl ping` | Answers when a Wye has the project open: prints the project's folder (with `--json`, its process id too) |
| `wye ctl threads` | One line per open thread: id, state, agent, branch (of its worktree, or of the one its agent made), title |
| `wye ctl new [--worktree NAME] [--agent NAME] [PROMPT...]` | Opens a thread, prints its id; with a prompt, sends it (once the worktree is made) |
| `wye ctl send ID TEXT...` | Sends a message |
| `wye ctl wait ID [--until STATE] [--timeout SECONDS]` | Waits until the thread no longer works, or reaches STATE; prints the state. SECONDS is a whole number (0: no timeout); anything else is a mistake in the command, exit 2 |
| `wye ctl state ID` | Prints the thread's state, without waiting |
| `wye ctl read ID [--transcript]` | The agent's last answer, or the conversation as Markdown |
| `wye ctl diff ID` | A unified diff of the changes the thread proposed that are still to review |
| `wye ctl answer ID yes\|no` | Answers the thread's question |
| `wye ctl mode ID ask\|auto\|plan` | Sets the thread's permission mode |
| `wye ctl stop ID` | Stops its turn |
| `wye ctl action NAME`, `wye ctl actions` | Runs a named action; lists them |
| `wye ctl query QUERY` | A query of [testing.md](testing.md#queries), such as `agent.state` |
| `wye ctl open PATH[:LINE]` | Opens a file, at a line when digits follow the last colon; `PATH:LINE:COLUMN` goes to the line. Any other colon is part of the name |
| `wye ctl browser ID open URL \| snapshot \| click REF \| type REF TEXT... \| screenshot PATH \| record on\|off \| close` | Drives the thread's browser, under its site rules and its mode; a call that fails exits with 1. See [agent-browser.md](agent-browser.md#scripts-and-external-agents) |
| `wye ctl mcp ID` | An MCP server on standard input and output that offers the browser's tools on that thread's browser; Wye names it to external agents |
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
(`id`), `thread.stop` (`id`), `thread.answer` (`id`, `allow`), `thread.mode` (`id`, `mode`),
and for a thread's browser `browser.call` (`id`, `tool`, `input`), `browser.record` (`id`,
`on`) and `browser.close` (`id`).

The skill (`documentation/skills/wye/SKILL.md`) can be copied where an agent looks for skills,
for example `.claude/skills/wye/` of a project.

`"control_socket": false` turns the socket off. Commands that agents run cannot reach it: the
sandbox keeps them off local sockets on macOS.

## Actions, keys and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `agent-threads` | | Agent > Threads… | List the open and closed threads, open one |
| `agent-search-threads` | | Agent > Search Threads… | Search what was said in every thread of the project, go to a message |
| `agent-next-attention` | Alt+Cmd+A | Agent > Next Thread Needing You | Show the next thread that asks, failed or finished |
| `agent-delete-thread` | | Agent > Delete Thread… | Delete the thread shown, after asking |
| `agent-move-thread-left` | | Agent > Move Thread Left | Move the tab of the thread shown one place to the left |
| `agent-move-thread-right` | | Agent > Move Thread Right | Move the tab of the thread shown one place to the right |
| `agent-new-worktree-thread` | | Agent > New Thread in Worktree… | A thread in a git worktree of its own |
| `agent-open-worktree` | | Agent > Open Worktree in New Window | A window on the thread's worktree |
| `agent-review-worktree` | | Agent > Review Thread's Branch | Commit what the thread left, review its branch here |
| `agent-take-work` | | Agent > Take Thread's Work… | Commit what it left, then merge, squash, or push and open a pull request |
| `agent-permission-mode` | | Agent > Permission Mode… | Ask, Auto or Plan for the thread shown |
| `agent-toggle-plan-mode` | Shift+Tab (in the message box) | Agent > Plan Mode On/Off | Plan mode on or off |
| `agent-trust-folder` | | Agent > Let Agents Run Commands Here… | Trust the project's folder |
| `agent-plan-comment` | | Agent > Comment on Plan… | Choose a step of the plan, or the whole plan, and comment on it |
| `agent-plan-revise` | | Agent > Revise Plan | Send the comments back for a new version of the plan |
| `agent-plan-proceed` | | Agent > Proceed with Plan | Leave plan mode and have the plan carried out |
| `agent-plan-proceed-in-threads` | | Agent > Proceed with Plan in Threads | The same, its independent steps in delegated threads |
| `agent-plan-open` | | Agent > Open Plan | The plan in a tab of its own, read as Markdown |

The Agent menu also has Agent Panel, New Thread, Rename Thread…, Copy Thread, Find in Thread…,
Pin or Unpin Message, Pinned Messages…, Close Thread,
Review Agent Changes, Accept All Changes and Reject All Changes. The panel's context menu has
Threads…, Search Threads…, Next Thread Needing You, Delete Thread…, New Thread in Worktree…,
Review Thread's Branch, Take Thread's Work…, Permission Mode…, Plan Mode On/Off, Comment on
Plan…, Proceed with Plan and Open Plan.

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
        // Commands run without asking in ask mode: one simple command starting with these
        // words. Only from your own settings. Default: []
        "allowed_commands": ["make test", "go test"],
        // Commands refused in every mode: these words one after the other anywhere in them.
        // Default: []
        "denied_commands": ["git push"],
        // Delegated threads one thread may have at work at once, 0..8; 0 takes the delegate
        // tool away. Default: 4
        "max_delegates": 4,
    },
}
```

## Limits

- A thread's file is rewritten whole each time; a very long conversation makes that slower.
  Images in queued messages are not kept. Threads are listed per project: the list does not show
  other projects' threads.
- Search Threads reads every thread's file when its list opens, in the window's own thread:
  with many long threads the list takes a moment to open. A thread closed or changed by
  another window while the list is open is searched as it was. A file that cannot be read is
  left out without a word. The search is of this project's threads only, and needs
  `ai.keep_threads` to find the closed ones.
- Threads open again only with the session (`restore_session`, not with `--no-session`).
- The `done` and `failed` marks are cleared only by showing the thread with the window in front.
  The Dock count is macOS only.
- A worktree's files are read when the thread starts and before each message: a file a command
  creates during a turn is not in `list_files` until the next message. A worktree is not made
  again for a thread opened after its worktree was removed. The branch name cannot be chosen
  beyond its first part.
- Review Thread's Branch reviews what is committed: it commits what was left first, so the
  review is always of commits, never of the worktree's files as they are. Its files cannot be
  edited from that review; open the worktree in a new window for that.
- Take Thread's Work… merges into the branch the project has checked out, whatever it is, not
  necessarily the one the thread started from. A pull request is opened only on GitHub (or GitHub
  Enterprise) and only through its web page: Wye does not fill in its title or text. The push
  runs in a terminal and is not followed: the page opens whether or not it succeeded.
- Removing a worktree is refused while one of its files is open with unsaved changes, which
  includes the agent's proposals that nobody accepted or rejected.
- A worktree an agent made by itself is seen from the files the agent reads and writes through tool
  calls that name them, and from the words of the commands it runs itself, which Wye reads without
  running a shell. A folder only a shell could tell (`cd $DIR`, `cd ~/x`, `cd -`, `cd` alone,
  `popd`, a substitution or a pattern) changes nothing: the thread keeps the place it had until the
  next file or command that names one. So does a command that goes to a worktree by other means
  (`git checkout` in the project's folder changes the project's branch, which the control shows
  anyway). The command read is the one a tool call of kind `execute` gives in its `rawInput`: the
  folder an agent asks of Wye's terminals (`terminal/create`) is not, nor are Wye Agent's
  `run_command` calls, which run in the thread's own folder. A worktree outside the project's folder
  is seen from a command, not from a file, since a file outside it is not one Wye leads anybody to.
  The last file or command decides: an agent that reads a file of the project's own folder, or runs
  `cd` to it, while it works in its worktree is said to be back. Such a worktree is never removed by
  Wye, and its branch is not reviewed or merged from the thread.
- Commands run without a terminal: they cannot be typed into, and one waiting for input waits
  until its time runs out. They end with their turn; nothing they start outlives it.
- On Linux the sandbox needs a kernel with Landlock; without it, commands are asked each time and
  run unconfined. It keeps commands off TCP only from Linux 6.7 (Landlock's ABI 4), and never
  off UDP or local sockets. It cannot keep `.git` closed inside the folder it opens, nor, in a
  worktree, the files that say where the repository is (`commondir`, `gitdir`,
  `config.worktree`): Landlock cannot take back what it allowed. It opens the folder of the
  branch's ref (`refs/heads/wye/`), so a command there can also change the other threads'
  branches, and not the lock on `packed-refs`, so a commit says it could not take it (the commit
  is made). On macOS, `sandbox-exec` is deprecated by Apple but still works. Neither confines
  reading.
- Allow and deny rules read the command's words, not what the shell will do: see Rules for
  commands. A project's allow rules can be removed only by editing `command_rules.json`.
- In ask mode an external agent's command may be asked twice: by the agent, then by Wye.
- A thread's tab moves only along the strip of the panel: it does not become a tab of the
  editors and does not go to another window. When the tabs do not all fit, it can be let go only
  among those drawn; the strip does not scroll under a drag. Move Thread Left and Move Thread
  Right reach every place. No test checks the look of the line that marks the place, nor of the
  title that follows the pointer, only where the tab ends up.
- A plan is commented on step by step, not line by line, and only in the panel: the tab of Open
  Plan is read-only. Only Wye Agent writes plans for review; an external agent's plan is a list
  in the conversation. The card's links are drawn in the conversation's text; no test checks
  their look, only what they do.
- A delegated thread starts from its task alone: it is not given the conversation of the thread
  that asked. Its result is its last answer, cut at 256 KB. Delegation is not offered to external
  agents, nor by them. A delegated thread that waits for your answer holds the thread that asked
  until you answer. A delegated thread whose worktree could not be made answers the call as
  failed. When Wye quits while a call waits, the call is answered as not finished at the next
  start, and the delegated thread is kept as any thread.
- `wye ctl` cannot name one window among several on a project: a request that acts in a
  window acts in the one used last. The socket is not given to terminals as `WYE_SOCKET`.
- The control socket was checked on macOS only. The sandbox was checked on macOS and, by the unit
  tests (writing, committing in a worktree, the network), on Linux 7.0 in the container of
  `make ci-linux`, where Landlock has ABI 4 or later; not on a Linux desktop.
