# Agent control plane: what Wye lacks compared with T3 Code, Orca and Herdr

## Purpose

Three products sell the same idea: one place from which a person runs many coding agents at
once, sees which of them needs attention, reviews what they did and ships it. T3 Code calls
itself a "control plane for coding agents", Orca an "agent development environment", Herdr a
runtime that agents live on. This document lists what each of them does that Wye does not, says
which of those gaps an existing plan already covers, and proposes an order of work.

It complements three documents and repeats none of them:

- [AGENTIC_PROMPT.md](AGENTIC_PROMPT.md) (phases A0 to A13) compares Wye with Delta and Zed. It
  goes the deep way: a persistent store under everything.
- [DIFF_GIT_PROMPT.md](DIFF_GIT_PROMPT.md) (phases G1 to G13) plans review and git in depth.
- [MISSING_FEATURES.md](MISSING_FEATURES.md) compares Wye as an editor with Zed and PyCharm.

Written on 2026-12-09 against the working tree of that day, which is ahead of the last commit
and in places ahead of the phase documents. What is said of the three products comes from their
sites as read that day; [Sources](#sources) lists what was read and what was not. All three ship
often (Orca's changelog shows several releases a week), so details will have moved.

## The three products

**T3 Code** (t3.codes, T3 Tools, MIT). A server runs on the machine that has the code and the
agent programs; a desktop application, a browser and phone applications are clients of it, and
all show the same threads. It is not an agent itself: it needs at least one installed (Claude
Code, Codex, Antigravity, OpenCode, Grok Build, Muse Code, Kiro, Pi, fx, or any ACP agent). Its
strengths are the thread list, source control with pull requests and issues from ten hosts, and
reaching one's machines from anywhere.

**Orca** (orca.dev, Stably AI, MIT). A desktop IDE in which every task gets its own git
worktree, its own agent terminal and its own browser tab. Any agent that runs in a terminal runs
in it; the same agent can be shown as a chat or as its raw terminal. Around that: an editor
(Monaco), a diff viewer with comments sent back to the agent, GitHub, Linear and Jira tasks, a
command line that agents use to start other agents, scheduled automations, and "bots" that
wake on events from Slack, GitHub and others.

**Herdr** (herdr.dev, Apache 2.0). Two products with one name that do not share state: a
terminal application (Herdr TUI) and a native desktop application built on a small server,
`herdr-core`. Both are terminal multiplexers that know what an agent is: panes survive the
client, each agent has a state (working, blocked, idle, done) that rolls up to its tab and
workspace, and a command line and socket let agents start, prompt, read and wait for each
other. It has no editor, no diff view and no git features.

The three overlap on five things, which are the heart of this document: many agents in parallel,
isolation of their work, knowing who needs attention, driving it all from scripts, and reaching
it from another device.

## How to read it

| Mark | Meaning |
| --- | --- |
| yes | Stated on a page that was read |
| partly | Present with a limit that the text names |
| no | The pages say it is absent, or the product has no place for it |
| ? | Not found on the pages read; unknown, not absent |

The "Plan" column names the phase that already covers a gap: `A` phases are in
AGENTIC_PROMPT.md, `G` phases in DIFF_GIT_PROMPT.md, `M` numbers are entries of
MISSING_FEATURES.md. **new** means no plan mentions it.

## Where Wye stands

Read from the sources, not only from the phase documents.

| Area | What exists |
| --- | --- |
| Agents | Wye's own loop on Anthropic or an OpenAI-compatible server, with five tools (list, read, search, edit, write), none of which runs a command. External agents over ACP, each a command named in the settings. ACP client capabilities: read and write text files; `terminal` is false. |
| Threads | Up to eight threads as tabs of the agent panel (`MAX_THREADS` in `src/app/agent.c`), each going on in the background, with a dot while working and a `?` while waiting for an answer. Rename, close, next. Not kept between runs. |
| Input | Text, selections and files as chips, files dragged in, up to a few images for Anthropic models and ACP agents that take them. |
| Model choice | Per thread: a model of the settings, another by name, or an external agent; the agent's own model, mode and options when it offers them over ACP. |
| Usage | Tokens in and out, speed, and context and cost when an ACP agent reports them, for the thread shown. |
| Edits | Proposed changes: nothing reaches disk until accepted, by hunk or whole, and saved. |
| Review | In the tree, not committed: a review view on any comparison (HEAD, index, merge base, a commit, a range), a file list with "reviewed" marks, comments anchored to lines, comments sent to the agent or exported, and a guide written by the model (`src/workspace/review.c`, `src/app/review.c`, `make smoke-review`). |
| Git | Status, staging by hunk, commit, switch or create a branch, fetch, pull, push (the last three in a terminal), file history, inline blame. No worktrees, no hosting. |
| Terminals | Real pseudo-terminals in the dock or any pane, and tasks from `tasks.json`. They end when Wye quits. |
| MCP | Client for servers over stdio named in the person's settings; forwarded to ACP agents. |
| Remote | `wye-host` shares a folder through `wye-relay`, with language servers; a guest edits it. No terminals, git or agents on the far side. |
| Scripting | `--script FILE` at start, for the hidden test runs. Nothing talks to a running Wye. |
| Windows | One window per process, one project per window. |
| Trust | `config_is_trusted` gates project servers, data sources and native extensions. |

## Summary

| # | Capability | T3 Code | Orca | Herdr | Wye | Plan |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Threads kept, listed, resumed after a restart | yes | yes | partly | no | A0, A3, M16 |
| 2 | Thread list across projects: pin, snooze, archive, unread | yes | yes | partly | no | A3 |
| 3 | Queue a message, steer a running turn | yes | ? | no | no | A4 |
| 4 | Rewind and fork a conversation, files included | partly | yes | no | no | A7 |
| 5 | Compaction of a long thread | yes | ? | no | no | A4 |
| 6 | One git worktree per task | yes | yes | no | no | A2 (differs), G9 |
| 7 | Setup scripts and copied ignored files for a new worktree | yes | yes | no | no | A2 |
| 8 | Several projects and repositories in one window | yes | yes | yes | no | M28 |
| 9 | Agent state rolled up to tab, project and window | yes | yes | yes | partly | new |
| 10 | System notification and sound when an agent needs the person | yes | yes | yes | no | A4 (one line) |
| 11 | An inbox of what needs attention | ? | yes | yes | no | new |
| 12 | Agent programs run as terminals and are recognised as agents | no | yes | yes | no | new |
| 13 | Terminals and agents outlive the window | yes | yes | yes | no | new |
| 14 | Agents resumed after the machine restarts | ? | yes | partly | no | new |
| 15 | Agents may run commands, with permission modes | yes | yes | n/a | no | A4, A13, M16 |
| 16 | Plan mode | yes | partly | n/a | partly | new |
| 17 | Sandbox for agent commands | partly | ? | no | no | A13 |
| 18 | A command line and socket that drive the running application | yes | yes | yes | no | A12 (differs) |
| 19 | An MCP server so outside agents can drive it | yes | ? | ? | no | A12 |
| 20 | Subagents, coordinator and workers | yes | yes | yes | no | A8 |
| 21 | Per-turn diff | yes | ? | no | no | A6 |
| 22 | Review comments on lines sent to the agent | yes | yes | no | yes | G3 |
| 23 | Commit message, pull request title and body written by a model | yes | yes | no | no | G6, G11 |
| 24 | Commit, push and open a pull request in one step | yes | yes | no | no | G11 |
| 25 | Pull requests: review, checks, reviewers, merge | yes | partly | no | no | G11 to G13 |
| 26 | Checks and review comments wake the agent | yes | yes | no | no | new |
| 27 | Issues (GitHub, Linear, Jira) as the start of a task | yes | yes | no | no | new |
| 28 | Agent programs installed from the ACP registry | yes | n/a | n/a | no | A4 |
| 29 | Several accounts per provider, limits and resets shown | yes | yes | no | no | new |
| 30 | Change provider in the middle of a thread | yes | yes | no | no | new |
| 31 | Sessions of other tools imported or attached | yes | yes | n/a | no | A12 |
| 32 | `@` mentions, slash commands, skills | yes | yes | n/a | no | A3, A4 |
| 33 | Voice input | yes | yes | partly | no | new |
| 34 | Built-in browser with element picker; device simulators | yes | yes | no | no | out of scope |
| 35 | Schedules and triggers that start agents | yes | yes | partly | no | new |
| 36 | Other machines over SSH in the same sidebar | yes | yes | yes | no | A11, M30 |
| 37 | A thread moved to another machine | yes | ? | no | no | A10, A11 |
| 38 | Web client | yes | ? | no | no | A12 |
| 39 | Phone application | yes | yes | yes | no | excluded by A |
| 40 | Port list and forwarding for dev servers | yes | ? | no | no | A11 (preview) |
| 41 | Secrets handed to agents without showing them | yes | ? | ? | no | A11, A13 |
| 42 | Managed policy for an organisation | yes | yes | ? | no | new |
| 43 | Extension or plugin registry | ? | yes | yes | no | M35 |
| 44 | Windows; self-update; package managers | yes | yes | yes | no | M37 |

"n/a" for Herdr: it shows the agent's own terminal, so permission prompts, plan mode, mentions
and slash commands are whatever the agent program draws.

## The gaps in detail

### 1. Threads that last

**Others.** In T3 Code a thread lives on the server: every client shows it, it survives a
restart, and the list has pinning, settling, snoozing, archiving, scratch threads without a
project and side chats. Messages can be queued while the agent works, or steer it; there is a
rewind and a stash in the composer. Existing sessions of Claude Code, Codex and Pi can be
imported. Orca has a session history from which a conversation is resumed, session restore,
"agent hibernation", and since its release 1.4.294 fork and rewind of a chat with any agent,
optionally rewinding the workspace's files too. Herdr brings back the layout after a restart
and, where an integration is installed, resumes the agent with the agent's own resume command.

**Wye.** Eight threads at most, per window, gone when the window closes. The conversation
cannot be selected or copied, is sent whole with every request, and ends when the context is
full. An external agent's session is never loaded again: `src/ai/acp.c` sends `session/new`
only. A message typed while the agent works is refused.

**Needed.**

1. Threads written to disk as they happen, per project, with a list to reopen them (A3, and
   item 4 of M16). ACP `session/load` for agents that advertise it.
2. A list that is not the row of eight tabs: across projects, grouped by state, with unread,
   pin and archive.
3. Queue and steer (A4), compaction (A4), copy of a message or thread (M16).
4. Rewind and fork (A7). Without the store of A0 a rewind can still restore files from the
   proposed-change baselines or from a commit made per turn in the thread's worktree, which is
   how the three products manage with git alone.

### 2. Isolation: a worktree per task

**Others.** This is the feature T3 Code and Orca are built around. T3 Code offers "New
worktree" when a thread starts, cleans worktrees up by a setting, and reads a checked-in
`t3.json` with setup, dev and settle scripts. Orca gives every task a real git worktree and
reads `orca.yaml` and `.worktreeinclude` (ignored files to bring along); it handles a folder of
several repositories as one project, has worktree checkpoints, and documents racing three
agents on the same task. Herdr has no worktree feature of its own; its guide shows an agent
being asked to make one, which then appears as a space nested under its repository.

**Wye.** No worktrees anywhere in `src`. Every thread of a window edits the same folder, held
apart only by the fact that edits are proposals in buffers. A file has one baseline, whichever
thread proposed the change.

**Needed.**

1. `git worktree add` for a new thread, on a new branch from a chosen base, in a managed
   folder; the thread's tools and ACP session rooted there.
2. A setup step for trusted projects, and a list of ignored files to copy or link (A2 names
   `.agents/prepare` and `.agents/linked`).
3. Cleanup when the thread is archived, refusing while there is unpushed or unsaved work.
4. A way to look at a worktree: it is a second project, so this needs several projects in one
   process (M28), or a window per worktree as a first step.

A2 plans managed checkouts that are not git worktrees, so that any number of threads can sit on
one branch. That needs the store first. Plain git worktrees need nothing but phase 9 and give
most of the benefit; the two are compatible if the thread only knows "a folder to work in".

### 3. Attention

**Others.** Herdr's whole design is here: each agent is working, blocked, idle or done; the
state is shown on the pane, the tab and the workspace; "done" stays until looked at; a sound
can play; the phone shows a banner. Orca has notifications, an inbox, an agents feed, workspace
cards with unread results and failures, and a status bar indicator. T3 Code keeps a "Working"
section, sends push notifications and shows live activities on phones.

**Wye.** A dot and a `?` on the thread's tab, visible only while the agent panel is open. No
system notification, no sound, nothing on the Dock icon, no notion
of unread. `src/platform` has no notification call at all.

**Needed.**

1. One state per thread (working, waiting for an answer, finished unseen, idle, failed), kept
   headless so the list, the status bar and a script can all read it.
2. A system notification and an optional sound when a thread starts waiting or finishes while
   its window is not in front; a count on the application icon. On macOS this goes in
   `cocoa.m`; on Linux through the desktop's notification service.
3. An "attention" list across threads and projects, and an action that jumps to the next
   thread that waits.
4. Optionally a command or webhook run on those events, so a person can forward them to a
   phone without Wye having a phone application.

### 4. Agent programs in terminals

**Others.** Orca and Herdr do not ask an agent to speak a protocol: anything that runs in a
terminal runs in them. Herdr TUI recognises 23 programs by their process and by reading the
bottom of the screen against "detection manifests", which it updates from its site; installed
integrations (hooks in the agent's own configuration) report state and session identity
instead. The newer `herdr-core` drops the scraping for an escape sequence that any program can
print, OSC 7501 (`state=blocked:app=my-agent`). Orca shows the same agent as a chat or as its
raw terminal and moves a conversation between the two.

**Wye.** A terminal is a terminal. An agent run in one is invisible to the agent panel, has no
state, and dies with the window.

**Needed.**

1. Parse a status escape sequence in `src/term` and attach the state to the terminal tab, with
   the same notifications as section 3. OSC 7501 is the candidate, since `herdr-core`
   already documents it; which agent programs print it was not checked.
2. Hooks for the agents that have them (Claude Code, Codex): a documented snippet, not an
   installer that edits other programs' settings behind the person's back.
3. Screen reading as a last resort only. It is a table that must chase every release of every
   agent; if done, it is a table in the repository, covered by a fuzz target like any decoder
   of untrusted input, and never fetched from the network.

### 5. Terminals that outlive the window

**Others.** Herdr's terminals live in a background server; quitting, updating or crashing the
client loses nothing, and `attach` goes back to a pane. T3 Code's threads live in its server
(`t3 up`, or a background service). Orca restores sessions and can pair with an always-on
server. Herdr is candid about the limit: a reboot ends the processes; only agents with a resume
command come back.

**Wye.** Phase 8's Limits: "Closing Wye ends what runs in its terminals." Agent threads end the
same way. The description of the session file in phase 4 does not list terminals.

**Needed.** A headless process that owns the pseudo-terminals and the agent processes, to which
the window attaches. Wye already builds two headless programs and keeps `src/term`,
`src/platform/pty.c` and `src/ai` free of graphics, so the parts exist; what is missing is the
split of the application into a client and that server, and a protocol between them. This is
the largest single item here and the one the remote features of section 11 also depend on.

### 6. Agents that may act

**Others.** T3 Code has four permission modes per thread (Supervised, Auto-accept edits, Auto,
Full access), a default per project, a cap set by managed policy, and a plan mode. Agents may
always ask questions. Orca shows "Approve for me" and Build and Plan modes for some agents, and
answers a worker's permission prompt in the coordinator's chat. All three default to, or
readily allow, full access.

**Wye.** The stricter extreme: its own agent runs nothing and cannot delete or rename, and an
ACP agent is told the client has no terminal. Permission questions from an ACP agent are shown
with the agent's own options. An ACP agent's mode can be chosen when it offers one, which is
where its plan mode appears; Wye's own agent has no plan mode. ACP `plan` updates and
`available_commands` are not handled in `acp.c`.

**Needed.** A command tool for Wye's agent and the ACP `terminal` capability, both running in a
visible terminal, only in trusted folders, behind permission modes (A4, A13, M16). A plan mode
for Wye's agent; the plan of an ACP agent shown as a list. An operating-system sandbox (A13).
Wye should keep what the others lack: with a worktree per thread, "edits are proposals" can
become "edits are written to the worktree and reviewed as its diff", but the default should
stay supervised.

### 7. A way in for scripts and agents

**Others.** Herdr: `herdr workspace create`, `pane split`, `agent start --kind codex`,
`agent prompt --wait`, `agent wait --until blocked`, `agent read`, `pane send-keys`,
`pane wait-output --regex`, all with JSON output over a local socket; `hc schema` prints an
OpenRPC description and `hc --skill` a manual written for agents. Orca: "anything you can do in
Orca, your agents can do too", for example `orca worktree create --name X --agent grok
--prompt "..."`. T3 Code: `t3 thread` for host scripting, an MCP server through which Claude
Code, Codex or a bot drive it, and tokens with scopes (`orchestration:read`,
`source-control:write`, `terminal:operate`...).

**Wye.** Every command is a named action, which is the right base, but only a window's keys,
menus and palette, a start-up script and an extension can call one. Nothing reaches a running
Wye from outside.

**Needed.**

1. A local socket per running Wye (Unix socket, mode 0600) speaking the JSON-RPC that
   `src/language` already has: run an action, list and create threads, send a prompt, read a
   thread's state and last output, wait for a state, open a file.
2. A `wye` subcommand as its client, with `--json` and exit codes.
3. The same surface as an MCP server (A12 plans one for threads and history).
4. A skill file that teaches an agent those commands.
5. Every request is input from outside: bounded, fuzzed, and each method has a permission
   class as A's ground rules ask. A thread started through the socket inherits no more
   permission than the one that asked.

A12 describes a command line for the forge (search threads, blame, mount worktrees). This is a
different thing, control of the live application, and can come much earlier.
[TESTING_PROMPT.md](TESTING_PROMPT.md) plans `app_query` for tests; the two should be one
mechanism.

### 8. Orchestration

**Others.** Orca: one agent splits a task, starts workers in their own workspaces and collects
their results. Herdr: helpers that live under a parent, report into its input and stop with it.
T3 Code: delegated and provider-native subagents whose approvals appear in the parent, one
agent handing a task to another provider, and (in beta) linked environments where agents manage
threads on another machine.

**Wye.** None. A8 plans subagents with profiles. With sections 2 and 7 done, a first version
needs no new concept: a parent agent uses the socket to start a thread in a new worktree and
waits for it.

### 9. Review

Wye is level here or ahead: hunk-by-hunk acceptance, a review view on any comparison,
"reviewed" marks, anchored comments sent to the agent, and a guide. T3 Code's review guide is
in beta and Orca's "annotate AI diff" is the same idea as Wye's comments. What is missing:

- A diff of one turn only (T3 Code: "a turn's diff shows only that turn's own edits"); A6.
- Attribution of lines to the agent or thread that wrote them (Orca lists "Attribution"); A9.
- A commit-by-commit view of a branch; G7.

### 10. Shipping: commits, pull requests, issues

**Others.** T3 Code: commit, push and open a pull request from one button, with titles, bodies
and commit messages written by a cheap model in the repository's style; draft, stacked and
amended pull requests; a pull request page with diffs, comments, checks, reviewers, files
viewed, merge and auto-merge; watching a pull request so that failed or passed checks, new
comments, conflicts or a merge wake the agent; tools that let the agent open, update and merge
pull requests; issues browsed and edited on GitHub, GitLab, Azure DevOps, Forgejo, Linear and
Jira; an option to strip agent co-author trailers on merge. Orca: commit and push, messages and
pull requests drafted from the diff, failing checks and review comments sent to an agent,
GitHub and Linear tasks listed with "start a workspace" on each, a Jira drawer.

**Wye.** Commit from the panel; push, pull and fetch in a terminal; no hosting at all.

**Needed.** G6 (commits), G11 to G13 (pull requests, remote comments, checks) cover the views.
Not in any plan:

- Checks and review comments delivered to the thread that made the branch, starting a turn.
- An issue as the start of a thread: list, pick, a worktree and branch named after it.
- Stacked pull requests.
- A separate cheap model for titles, messages and summaries (Wye has `completion_model`, used
  for completions only).

### 11. Other machines and other devices

**Others.** T3 Code is client and server by construction: a hosted web client, phone
applications, a relay that needs no open port (free for three hosts), pairing on a LAN or over
Tailscale with a code, environments added over SSH with the runtime installed for the person,
automatic choice among several routes, new threads spread over several machines, "continue on
another machine" (conversation and uncommitted files move to a worktree there), guest links to
a live thread, streamed browser tabs and forwarded ports. Orca: a remote server, SSH hosts,
WSL, a cloud virtual machine per worktree, a phone application that notifies, replies and
edits files. Herdr: any machine reachable over SSH appears in the same sidebar, and its phone
application connects by SSH with no account and no server in between.

**Wye.** `wye-host` and the relay carry buffers, the file list and language-server answers.
Terminals, git, tasks and agents act on the guest's own folder. No browser or phone client.

**Needed.** The server of section 5 reachable through the transport of phase 11: terminals,
agent threads and git on the host, shown in the guest's window (M30 says the same for remote
development; A11 calls it a personal runner). Adding a machine by SSH, with `wye-host` copied
there. A10 to A12 then cover sync, moving a thread and a web client. AGENTIC_PROMPT.md leaves
phones out; all three products have one, so that choice deserves a second look once section 3's
webhook shows how much a phone is missed.

### 12. The composer

Missing against T3 Code and Orca: a picker on `@` for files, folders, threads and models; `#`
for pull requests; slash commands and skills, including those an ACP agent announces; voice;
a capture of a window with its accessibility text; pins and boxes drawn on an attached image;
files in the answer to an agent's question; links that open Wye with a prefilled draft. A3 and
A4 plan mentions, skills and instruction files. Visual replies (inline HTML, MCP Apps) need a
browser engine and fall under section 14.

### 13. Providers, accounts and usage

Missing: installing agents from the ACP registry (A4); more than one instance of a provider,
each with its own environment and endpoint; work and personal accounts side by side; how much
of a subscription's limit is used and when it resets; tokens and cost summed over threads and
days; changing provider in the middle of a thread with the context handed over; remote MCP
servers with OAuth and a list to manage them (A4). Orca switches account automatically when a
limit is hit; T3 Code deliberately does not. Wye should not either: it is the kind of feature
that sits badly with providers' terms.

Wye is ahead on one point: its own agent works with a local model. T3 Code states that it does
not, and uses local endpoints only for titles.

### 14. Browser, devices, computer use

T3 Code and Orca embed Chromium: preview tabs per worktree, an element picker that puts a
node's HTML and styles into the prompt, recordings, imported browser profiles, and iOS and
Android simulators beside the agent; Orca adds control of desktop applications. Wye's rule
against new dependencies and against a browser engine puts this out of scope, as
AGENTIC_PROMPT.md already says. A small part fits: listing the ports that a thread's terminals
listen on, and opening one in the system's browser.

### 15. Automations

Orca: prompts on a schedule ("nightly dependency bumps"), and bots with a name, memory in
Markdown files and triggers (schedule, pull request opened, check failed, review requested,
webhook) reachable from Slack, Linear, GitHub and others through a hosted relay. T3 Code: a
Labs feature of durable multi-stage workflows with schedules, webhooks and approvals, and
scheduled tasks per environment. Herdr: local plugins with event hooks.

Wye has none and no plan mentions it. With the socket of section 7, `cron` and a shell script
do the scheduled part with no code in Wye; triggers from a hosting service follow from section
10's "checks wake the agent". Chat-service bots need a hosted relay and are a business, not a
feature.

### 16. Around the product

| Gap | Others | Plan |
| --- | --- | --- |
| Windows | all three | M37 |
| Self-update, Homebrew and Linux packages | all three | M37 |
| Registry of extensions | Orca plugins, Herdr mods and plugins | M35 |
| Policy file for an organisation (cap permission modes, turn features off) | T3 Code, Orca | new |
| Screen-reader announcements | T3 Code | M38 |
| Translated interface | T3 Code (ten languages) | new |
| Secrets from 1Password shown as cards in a thread | T3 Code | A11, A13 |

Usage telemetry is something all three send in some form and Wye does not; that is not a gap.

## What the three lack that Wye has

Worth stating so the order of work does not trade it away.

- An editor with language servers, a debugger, data sources and edit predictions in the same
  window as the agents. Herdr has no editor; T3 Code has diffs and a terminal but no editor on
  the pages read; Orca embeds Monaco.
- Proposed changes accepted hunk by hunk before anything is written.
- Live shared editing on a CRDT buffer, which is also the base for the store of A0.
- An agent of its own that needs no other program, and works with a local model.
- A trust gate before anything of a project runs. T3 Code's default for new threads is full
  access.

## Suggested order

Each step is useful alone and none needs the store of A0. They are named C1 to C9 so they do
not collide with the A, G and T phases.

| Step | What | Sections | Depends on | Done when |
| --- | --- | --- | --- | --- |
| C1 | Threads on disk, a thread list, copy, queue | 1 | phase 12 | Twenty threads on two projects survive a restart, drafts included |
| C2 | Thread states, notifications, sound, attention list | 3 | C1 | With the window hidden, a thread that asks a question is answered within a minute because the person was told |
| C3 | A git worktree per thread, setup step, cleanup | 2 | C1, phase 9 | Three agents work on one repository at once and no file of one appears in another's diff |
| C4 | Command tool, ACP terminal, permission modes, plan mode | 6 | C3, trust | An agent runs the tests in its worktree after one approval, and is refused a write outside it |
| C5 | Control socket, `wye` client, skill | 7 | C1 | A shell script starts a thread, waits for it to finish and prints its diff |
| C6 | Status escape sequence and hooks for agents in terminals | 4 | C2 | Claude Code in a terminal tab shows as waiting and notifies like a panel thread |
| C7 | Generated messages, pull requests, checks that wake the thread, issues | 10 | C3, G6, G11 to G13 | An issue becomes a merged pull request without leaving Wye, with one failing check fixed by the agent |
| C8 | A headless server owning terminals and threads; attach | 5 | C1, C5 | Wye is killed in the middle of a turn, started again, and the turn's output is complete |
| C9 | That server on another machine; SSH setup | 11 | C8, phase 11 | A thread on a second machine is driven from the laptop, which is then closed for an hour |

Subagents (section 8) follow C3 and C5 with little new code. C1 to C5 are the part that makes
Wye comparable with the three as a place to run agents; C6 to C9 widen it.

## What not to copy

- **Full access by default.** Supervised stays the default, and C4 lands with the trust gate
  and the first two items of A13.
- **Detection rules fetched from a server.** Herdr TUI updates its manifests from its site
  unless told not to. Wye makes no request the person did not ask for.
- **An installer that edits other programs' configuration.** Document the hook; let the person
  add it.
- **Automatic account switching** when a subscription's limit is reached.
- **A hosted relay with accounts and tiers.** `wye-relay` is self-hosted and stays so.
- **An embedded browser engine**, and with it simulators, element pickers and HTML replies.
- **Bots in chat services.**

## Open decisions

- [ ] Git worktrees now and managed checkouts later (A2), or wait for the store. This document
  argues for the first.
- [ ] Where a worktree is shown: a window per worktree, or several projects per process (M28)
  first.
- [ ] Whether C8's server is a new program or `wye-host` grown to hold terminals and threads.
- [ ] The thread file format of C1, chosen so that A3's "a thread is a document in the store"
  can import it.
- [ ] OSC 7501 as the status sequence, or one of Wye's own with 7501 read as well.
- [ ] Whether the phone stays out of scope once notifications can be forwarded.
- [ ] One mechanism for the control socket and for TESTING_PROMPT.md's `app_query`.

## Sources

Read on 2026-12-09 through a fetching tool that returns page text; collapsed sections and
pages behind scripts may be missing. Counts shown on the sites (stars, installs, plugins) are
left out: they are marketing and change daily.

### T3 Code

- Read: t3.codes (home), t3.codes/docs (index, with one line per guide), t3.codes/download,
  /docs/faq, /docs/permission-modes, /docs/source-control, /docs/remote-access,
  /docs/telemetry, and the README and docs index of github.com/pingdotgg/t3code.
- Known only from the index's one-line descriptions, so stated here with less certainty: the
  thread sidebar (pin, settle, snooze, archive, side chats), the composer (queue, steer,
  mentions, `/goal`, stash, rewind), diffs, terminal, browser and devices, voice, workflows,
  `t3.json`, keybindings, appearance, the provider guides, outside agents over MCP, mobile
  notifications, usage, the background service, the CLI reference and managed policy.
- Not found: what its plan mode does; checkpoints beyond "rewind"; its technology.

### Orca

- Read: orca.dev (home), /docs (index and navigation), /changelog, /download, /enterprise,
  /bots, and the README of github.com/stablyai/orca.
- Not read: /plugins, /docs/telemetry, /docs/settings, /docs/bots, /docs/cli, /docs/mobile,
  /docs/ssh, /docs/ways-to-run, /docs/review, /docs/browser, /docs/agents, and the answers of
  the collapsed FAQs. `orca.yaml`, `.worktreeinclude`, hibernation, checkpoints and
  orchestration are therefore known by title and one sentence each.
- Not found: a sandbox, GitLab, queueing of messages, a web client, prices.
- The home page and the README list different sets of supported agents.

### Herdr

- Read: herdr.dev (home), /core, /tui, /mobile, /download, /guide, /tui/docs (index),
  /tui/docs/agents, /tui/docs/agent-automation, /tui/docs/integrations, and the README of
  github.com/herdrdev/herdr.
- Not read: the TUI's install, concepts, keyboard, session-state, persistence, connecting
  machines, configuration, plugins, marketplace, CLI reference, socket API and agent skill
  pages; the gallery, blog and privacy pages; the `herdr-app` and `herdr-core` repositories.
- The application's pages say state is reported by OSC 7501 with "no screen scraping"; the
  TUI's documentation describes reading the screen. They are two products; both statements
  are reported above under the product they belong to.
- The agents page lists 23 recognised programs while the home page says 22.

### Wye

- `src/ai/acp.c`, `src/ai/tools.c`, `src/app/agent.c`, `src/app/review.c`,
  `src/workspace/review.h`, the action table in `src/app/workspace.c`, the flags in
  `src/app/main.c`, and the "Limits" sections of phases 4, 8, 9, 11, 12 and 13.
- `phase-12-ai.md` says a picture is refused and describes one thread; the code attaches
  images and keeps eight threads. The table "Where Wye stands" follows the code.
