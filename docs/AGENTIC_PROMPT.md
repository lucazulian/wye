## Purpose

[PROMPT.md](PROMPT.md) takes Wye to an IDE close to Zed. This document is the second plan: everything to add so that Wye also does what Delta does. Delta (delta.dev, from the makers of Zed, in public beta) calls itself "the code forge built for agents": you describe a change in a thread, an agent works in an isolated copy of the repository, every edit and message is recorded in a shared history (DeltaDB), and people review, comment, fork, rewind and merge that work together.

The plan has 14 phases in five stages, named A0 to A13 so they do not collide with phases 0 to 13. It was written from Delta's site and documentation as read on 2026-12-07; Delta is in beta and will have moved on. Where this plan says "as in Delta", the exact behaviour is in the pages listed at the end.

## Evaluation

**Zed and Delta are different products.** Zed is an editor with an agent panel. Delta is not an editor: it is a workspace where the thread is the main view, and files, diffs and terminals open beside it. Its novelty is underneath: a database that records every edit, by a person or an agent, as it happens, and keeps the conversation that caused it.

**Wye already has the hard part.** DeltaDB is described as a CRDT in which each edit is a delta with a stable identity, its author and the version it builds on; each file is text plus a B-tree recording which delta created each character; versions are immutable trees that share structure; concurrent edits resolve the same way on every machine. That is the buffer of phase 1: Lamport ids, fragments, a metric tree, O(1) snapshots, convergence in any order. Three things in Wye exist for one buffer in memory and must grow to a repository on disk:

| Wye today | What Delta needs |
| --- | --- |
| One buffer per file, in memory | A worktree: a file tree and all its files, as one replicated object |
| Operations kept in a log in memory | A persistent store, with history back to the first edit |
| Insertion id says which replica typed a character | The same id leads to the person, the agent, the thread and the message |

**What Zed's agent features add to PROMPT.md phase 12.** Phase 12 lists inline completion, an agent panel, reviewable diffs and an MCP client. Zed today also has: several threads running at once, a threads sidebar and history, queued messages and steering, automatic compaction of long threads, tool permissions (allow, deny, confirm), agent profiles, subagents, terminal threads, instruction files (`AGENTS.md` and the compatible names), skills, external agents over the Agent Client Protocol (ACP) with a registry, and one worktree per thread. Phases A3 to A8 cover all of them, so phase 12 can shrink to "edit prediction and inline assistant" once this plan is adopted.

**What not to copy.**

- Delta's own agent has no permission system and no sandbox, and repository scripts run without asking. Their documentation says so and puts the safeguards on the roadmap. Wye should ship them from the start (phase A13).
- Hosted models, plans, organizations and billing are a business, not a feature. Wye uses the user's own keys and agents, and its server is self-hosted.
- Phone layouts, the Conductor importer and the embedded browser tabs are left out. Jujutsu support is optional.

## Ground rules

These add to the rules of PROMPT.md.

- **Git stays the source of truth for commits.** Commits, branches and remotes are Git's. The store records everything in between and never replaces Git.
- **The store is local first.** Every feature works on one machine with no server. Sync is an addition, as networking was for the buffer.
- **Everything shared is a delta.** File edits, file-tree changes, messages, drafts, comments, highlights and verdicts are operations in the same history, with the same ids, ordering and convergence test.
- **Agents never touch live state.** An agent reads and writes a worktree through the same operations as a person. Background work still receives immutable snapshots.
- **Menus follow the actions.** As PROMPT.md asks, a phase that adds commands a user should find adds them to the menu bar and to the context menus of what they act on (threads, changes, comments, terminals).
- **Every agent action is a named action** with a permission class, callable from the UI, the CLI and other agents.
- **The core runs headless.** Store, worktrees, threads, the agent loop and the runner are modules that never link graphics: they must run in the CLI, in a runner and on the sync server.
- **Nothing in a repository runs or instructs an agent before the user has trusted that repository.**

## Architecture

Six modules, added after the ten of PROMPT.md. Each uses only the modules before it.

11. **store**: persistent operation log, snapshots, replica identity, garbage-free history.
12. **worktree**: file-tree CRDT, one text CRDT per file, Git import, checkouts on disk.
13. **thread**: conversations as deltas, drafts, comments, highlights, forks, rewind.
14. **agent**: model providers, the agent loop and its tools, ACP client, subagents, permissions.
15. **runner**: executes turns for a thread on a machine: local, personal or cloud.
16. **forge**: sync server, sharing and access, search, attribution queries, CLI, MCP server.

Modules 11 to 16 never touch graphics. The thread UI, the Changes view and the blame column live in **workspace** and **features**.

## Dependencies on PROMPT.md

| Needs | For |
| --- | --- |
| Phase 4: UI, panes, tabs, actions, palette, file tree | Every view in this plan |
| Phase 7: multibuffer | The Changes view and the change guide |
| Phase 8: terminal | Inline terminals and agent commands |
| Phase 9: git | Import, diff bases, the `local` remote, landing |
| Phase 11: transport, relay, presence | Sync and shared threads |
| Phase 12: HTTP client with streaming | Model providers |

Phases A0 to A2 need only phases 1 and 9 and can start early. They are the long, invisible part, like phase 1 was.

## Stage A: the store (phases A0-A2)

The stage ends when a repository can be opened, edited by two replicas, closed, and reopened with its whole history.

### Phase A0: persistence

- An append-only operation log on disk per document, with checksums, and periodic snapshots of the fragment tree so opening is not a replay from the start.
- Replica identity that survives restarts: an actor id per device and user, mapped to the small replica ids the buffer uses.
- Crash safety: a torn write loses at most the last operation, never the file.
- Compaction of the log that keeps identity: the in-memory limits of phase 1 (hidden text and operations kept forever) become a disk format.
- Loading on demand: a document that is not open costs nothing in memory.

**Done when** the convergence fuzz test passes with replicas that are killed and restarted from disk at random points.

### Phase A1: worktree

- A file-tree CRDT: create, delete, rename and move of files and folders as operations, with a rule for concurrent moves and for edit against delete.
- One text CRDT per file, created lazily. The Git blob is the starting text of a file, so an unedited file costs nothing.
- Import from Git: every tracked file, uncommitted changes to tracked files, and untracked files that are not ignored. Ignored files stay on their machine. `.gitignore`, `.git/info/exclude` and the global ignore file are honoured (`src/workspace/ignore.c` is ready).
- A worktree version is an immutable tree: a snapshot of a whole repository costs one reference, and a new version adds only the path to the change.
- Binary and very large files: stored as whole-file replacements, not as text.
- The project must be the top-level folder of a Git repository with a remote, as in Delta; this plan may relax "with a remote" for local use.

**Done when** two in-memory replicas of a 10,000-file repository converge under random file-tree and text operations, and a snapshot of the worktree is O(1).

### Phase A2: checkouts

- Materialize a worktree as real files, and keep both in step: edits on disk (by a build, a formatter, another editor) become operations, and remote operations are written to disk.
- Managed checkouts in a `.wye` folder inside the clone, or in a managed directory. Not Git worktrees, so any number of threads can sit on the same branch.
- Copy-on-write clones for new checkouts (APFS `clonefile`, reflinks on Btrfs and XFS), plain copy elsewhere.
- Each managed checkout is its own Git repository with two remotes: the source remote under its original name, and `local`, pointing at the user's clone.
- Setup hooks, only for trusted repositories: `.agents/prepare` on every new checkout, `.agents/linked` listing ignored files to symlink into every checkout (for example `.env`).
- Line endings preserved per file (`core.autocrlf`, `core.eol`, `.gitattributes`).
- Archive removes a managed checkout from disk; opening the thread re-creates it from the store.
- Recovering a project folder that moved, confirmed by its remote.

**Done when** `cargo`-, `make`- or `npm`-style builds run in a managed checkout while an agent edits it, and nothing is lost or duplicated after an hour of both.

## Stage B: threads and agents (phases A3-A5)

The stage ends when a change can be requested in a thread, made by an agent in its own checkout, and watched as it happens.

### Phase A3: threads

- A thread is a document in the store: messages, tool calls with inputs and outputs, attachments and events are deltas. A thread has zero or more projects, and one worktree per project.
- The thread view is a primary view of the workspace: transcript, composer docked at the bottom, files, diffs and subthreads as tabs beside it, with splits.
- Drafts are part of the thread and persist. Editing a sent message discards what followed and asks again.
- Mentions with `@`: files and directories, threads, users, terminals, models; pasted thread links become titled links.
- Where a new thread works: an isolated worktree (default, started from the fetched default branch or a configured one), the existing local checkout (not isolated, with a warning listing the other threads using it), or an existing Git worktree. Locked once the agent has used it.
- Sidebar: threads grouped by project, time, state, owner or tags; sorted by creation, last prompt, last response or by hand; tags and colors; bookmarks; pin; read and unread.
- Lifecycle: close, archive, reopen. A turn keeps running when its thread or window is closed; archiving stops it and its background terminals.
- Go to thread, with a search language (`repo:`, `from:`, `after:`, `during:`, AND, OR, NOT).
- Highlights: mark a passage, add a personal note, list them in a panel; a note can become a comment.
- Projectless threads.

**Done when** twenty threads on three projects stay organized for a working week, and closing and reopening Wye restores every one of them, drafts included.

### Phase A4: the agent

- Model providers behind one interface: Anthropic, OpenAI-compatible, local servers; the user's keys; streaming; images. Per-thread model and reasoning effort, switchable mid-thread.
- Wye's own agent loop with tools: read file, edit file, apply patch, write, move, delete, create directory, list directory, find path, grep, diagnostics, fetch, terminal, load skill, spawn agent, message thread. Edits go through the worktree, so they are recorded and attributed.
- Queued messages while the agent works, with send now and steer.
- Compaction of long threads, automatic near the context limit and on demand. The full transcript stays in the store.
- Instruction files, first match wins: `.rules`, `.cursorrules`, `.windsurfrules`, `.clinerules`, `.github/copilot-instructions.md`, `AGENT.md`, `AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, plus a personal file. Skills under `.agents/skills/<name>/SKILL.md`, invoked by name or as a slash command.
- External agents over ACP: Claude Agent, Codex and any other ACP agent run in the same thread UI, with their own authentication and their own permission prompts shown to whoever's machine runs the turn. Installation from the ACP registry or as a custom command.
- MCP client: local and remote servers, tools and prompts, OAuth for remote ones; servers are forwarded to external agents over ACP.
- Follow the agent: the file pane jumps to each file it touches.
- Notifications and a sound when a thread finishes or waits; token usage shown per thread.
- A built-in help mention that answers questions about Wye from its own documentation.

**Done when** Wye's agent and Claude Agent each complete the same multi-file change in separate threads of the same project, at the same time, without seeing each other's files.

### Phase A5: terminals in threads

- An interactive terminal inside the composer, opened by `!` at the start of an empty line or from the `@` picker, running in the thread's checkout. Sending leaves a frozen snapshot in the transcript; the session stays alive.
- Prefill from a shell code block without running it.
- Background mode for the user's terminals (a dev server, a watcher).
- Agent commands are separate from the user's terminal: a plain shell, a global maximum timeout, `direnv` loaded when present and trusted.
- Agent background commands: the turn continues, the agent is told the exit status and last lines when the command ends (starting a new response if the thread is idle), and can read output, send input, stop or list them. At most ten per thread.
- A command that produces nothing for 60 seconds and looks like it is waiting at a prompt is moved to the background so the agent can answer it.
- A running-terminals menu for the thread and its subthreads, with stop and stop all.
- Edits made by a terminal command are recorded and shown as a diff in the thread.
- In a shared thread everyone sees a terminal's output; only the person who opened it can type.

**Done when** an agent starts the project's dev server in the background, runs the tests against it, answers an interactive prompt, and the user stops the server from the menu.

## Stage C: review and history (phases A6-A9)

The stage ends when a change made by agents is reviewed, corrected, merged and landed without leaving Wye, and every line can be traced to the conversation that produced it.

### Phase A6: changes and comments

- A Changes view built on the multibuffer, with a comparison selector: since the merge base with an upstream ref, since the last commit, since the last turn, since any point of the transcript, or one commit.
- Per-file "seen" checkbox that folds the file and clears when the file changes again; progress such as 3/17; collapse and expand all; search across the diff; renamed and moved files shown as such.
- Multi-project threads: a comparison branch per project and a project filter.
- Comments: a note attached to a selected span of the transcript or of code, stored as a pair of anchors so it stays with its text. Comment mode is the default in the Changes view: selecting and typing comments instead of editing.
- Pending comments are delivered with the next message, or on their own. The agent answers each one, and the answer links back to the comment. Replies form a discussion; teammates' comments work the same way.
- Delivered comments collapse into gutter marks. A comment on deleted code opens the version it referred to.
- A file version selector: latest, or before the last turn, without reverting anything.
- CI status of the thread's last pushed commit in the header and the sidebar.

**Done when** a 20-file agent change is reviewed with ten comments, the agent addresses each in one turn, and the second pass only shows the files that changed again.

### Phase A7: rewind, fork, merge

- Rewind: revert a conversation to any message; the worktrees return to what they were at that point, with no commit involved. The removed part stays in history.
- Fork: a subthread with a copy of the conversation and of the worktrees at the fork point, or at any earlier message. A fork is two snapshots and a copy-on-write checkout: no directories or branches to clean up. Send a message straight to a new fork.
- After a fork, files do not sync between fork and parent. Merge into parent, or pull from a subthread, brings file changes back; it never commits or pushes. Selected worktrees can be merged between any threads of the same family.
- Subthread navigation: a tree of the family, open as primary or in a tab, back to the parent.
- Review threads: a fork whose agent writes a change guide, a walkthrough of the change in the order that explains it best with focused diffs, and where a person submits a verdict, approve or request changes, posted to the parent. Edits made in the review can be pulled into the parent from the verdict.
- Landing: a merge button that forks a dedicated subthread and runs the project's merge skill, which defines the strategy (rebase, squash, pull request, checks). The result, merged or failed with branch, commit and CI status, appears as a card in the parent.
- Bringing work out without a merge skill: push a branch to `local`, or publish through the source remote and open a pull request.

**Done when** two approaches to the same task are tried in two forks, one is discarded, the other is reviewed, merged into the parent and landed through a merge skill.

### Phase A8: subagents

- A subagent is a subthread with a fresh conversation that reports its final result to its parent. It receives only the task context the parent gives it.
- Three built-in profiles: Worker (implements, full tools, isolated copy of the parent's worktrees), Scout (gathers information, works in the parent's checkout, no edit tools) and Reviewer (checks changes, isolated copy, no edit tools). Custom profiles. A profile fixes the role, the model and the worktree mode.
- Unlike Delta, Scout and Reviewer are enforced as read-only: their terminal is sandboxed against writes (phase A13).
- Delegation setting: only when asked (default), whenever useful, or off. A per-task model override from the message.
- Workers can delegate further; their work is merged by the parent on request, never automatically.
- Agents can message other threads; both sides show a folded sent and received event, and an idle receiver starts a new response.
- The user can open a subagent, steer it, stop it or take over.

**Done when** a parent agent splits a task among three workers and a reviewer, merges their work, and the transcript shows who did what.

### Phase A9: agent blame

- Attribution comes from the store: the insertion id of every character leads to its actor, thread and message. It is recorded for Wye's agent, external agents in a thread, terminal commands, and people typing.
- At the cursor: a summary at the end of the line with the threads that wrote it, or the Git author and date of its commit, or "uncommitted". A selection summarizes its lines.
- A blame column: colored bar per thread or commit, who and how long ago, click to open the thread at the edit or the commit's diff.
- A popover with two tabs: threads (open thread, jump to latest edit, copy link) and commits (open diff, copy SHA, and the threads behind the commit).
- Attribution highlights that color the text by thread or commit. Deleted lines in a diff show who wrote them.
- Attribution survives commits and rewritten history: amend, rebase and soft-reset squash in a checkout are followed automatically; squash-merged pull requests are followed through the forge; cherry-picks through an explicit alias command.
- A thread the reader cannot open is shown as private, with no title or link.
- "No record" never means "written by a person": it is shown as Git-only.

**Done when** for any line of Wye's own source written after this phase, one click opens the conversation that produced it.

## Stage D: sharing (phases A10-A12)

The stage ends when a thread started on a laptop continues on another machine and is joined by a second person.

### Phase A10: sync and shared threads

- A sync server, self-hosted: it stores operation logs, relays them, and authenticates. It extends the relay of phase 11 with storage. Each client keeps a full replica and works offline.
- Sharing a thread: private (default), invited people, or everyone in an organization; invitations by email or name that expire; the owner changes access, invitees join as editors. An option to share automatically when the change lands.
- Links to a thread, to a position, to a selected passage or to a comment. A link never grants access by itself.
- Joining: a desktop joiner gets isolated checkouts of the thread's worktrees; edits sync between everyone's checkouts live.
- Presence: avatars in the header, focused or recently seen; follow a collaborator through the conversation, files and diffs.
- Shared drafts: everyone sees drafts as they are typed, so people can talk before involving the agent. Sending submits every trailing draft, each under its author.
- Mentions of people, with an inbox for mentions and invitations.
- A turn runs where its sender is, never on the owner's machine, and uses the sender's keys.
- Threads list synced across a user's devices; local history of an archived thread is dropped once the server has it.
- An organization overview: search every shared thread by text, repository, author and date.

**Done when** two people on different networks steer the same agent thread for an hour, one of them joining halfway, and their checkouts match.

### Phase A11: runners

- A runner executes the turns of a thread on some machine. A button in the composer chooses where turns run: this machine, another of the user's machines, or a cloud runner. Each participant chooses for their own turns.
- Personal runner: a headless `wye runner serve` on another computer, named, listed when online, driven from any device.
- Cloud runner: a Linux sandbox on infrastructure the user controls (a container or a virtual machine; Delta's are hosted). It checks out the thread's worktrees from the sync server and has nothing from the user's computer: no ignored files, no local services, no credentials.
- Setup: `.agents/setup` runs once before the first turn, and the machine is snapshotted after it so later runners start fast.
- Environment variables and secrets stored encrypted, never shown again, redacted from transcripts and terminal output.
- Git access from a runner through a credential helper, so the agent can push and open pull requests as the user.
- Preview: the agent starts a dev server and returns an authenticated URL for it.
- Lifecycle: sizes, a cap on simultaneous runners, pause after ten idle minutes, resume on the next turn, terminals closed after an hour, deletion with the thread.
- Turns continue while the laptop sleeps, and can be started from the web client.

**Done when** a thread started on a laptop is moved to a runner, the laptop is closed, and the finished change is reviewed from the browser.

### Phase A12: CLI, MCP server, web

- A `wye` command line for the forge, scriptable (`--json`, exit codes): search threads, ask a question answered from past transcripts, share, fork, list and mount worktrees as a local checkout, blame a file, alias commits.
- Plugins that sync sessions of agents running outside Wye, first Claude Code: share a session, join one from a link, with a choice between private sync, organization sharing and manual. A documented plugin interface for other harnesses.
- An MCP server that gives agents in other tools access to threads, comments and repository history.
- A web client: threads, review and comments on replicated files with no checkout. No shell without a runner.
- Repository-level context: comments and conversations across every worktree of a repository.

**Done when** a session started in Claude Code in a terminal is shared, joined in Wye by someone else, and found a week later with `wye thread search`.

## Stage E: safety (phase A13)

It is listed last but its first two items must land with phase A4.

### Phase A13: permissions, sandbox, trust

- Tool permissions for Wye's agent: allow, deny or confirm per tool and per pattern, with defaults that confirm anything destructive or outside the worktree. Requests go to the person whose machine runs the turn and are never approved automatically.
- Sandboxing of agent commands at the operating-system level: write access limited to the checkout, network policy per thread, no access to credentials unless granted. Read-only profiles are really read-only.
- Worktree trust: before a repository's hooks (`.agents/prepare`, `.agents/setup`, `.envrc`), instruction files and skills take effect, the user is shown them and asked once. A shared thread does not inherit trust from its owner.
- Prompt injection: content fetched from the web or read from untrusted files is marked as data for the model, and tools that send data out need confirmation when the turn has read untrusted content.
- Secrets: redaction in transcripts and terminal snapshots before anything is stored or synced.
- An audit view per thread: every tool call, its permission decision and who approved it.

**Done when** a repository with a hostile `AGENTS.md` and a hostile setup script cannot read a file outside its checkout or reach the network without the user saying yes.

## Out of scope

- Hosted models, plans, billing, organizations as a paid product.
- Phone and tablet layouts.
- Importing chats from other tools.
- Embedded browser tabs the agent can drive.
- Jujutsu support.
- Announced by Delta but not shipped when this was written: code annotations anchored to code, a graph view of how a repository evolved, agent-to-agent coordination across tools, read-only access levels for shared threads. They become phases once Delta shows what they are.

## Open decisions and risks

**Decisions**

- [ ] Store format: one log per file, or one per worktree. Decides how forks and compaction work; to settle before A0.
- [ ] Is a remote required to open a project, as in Delta, or only to share it.
- [ ] Merging two worktrees that diverged after a fork: replay as CRDT operations, or a three-way merge per file with conflicts shown for review.
- [ ] Where thread UI lives: a second kind of primary view beside the editor, or the editor becomes a tab of the thread as in Delta.
- [ ] Cloud runner substrate: containers, micro virtual machines, or a provider's sandbox API.
- [ ] Which sandbox mechanism per platform (Seatbelt on macOS, Landlock and seccomp on Linux).
- [ ] Authentication for the self-hosted server.

**Risks**

- **This is a second project of the size of the first.** Stages A to E are on the order of years of evenings. Mitigation: stage A and B alone give a useful single-machine product; D can wait.
- **The store must never lose work.** A bug in A0 to A2 destroys trust in everything above. Mitigation: the convergence test extended to disk, kills and file-system races, running from the first day of A0.
- **Two writers on the same files.** A checkout is edited by Wye and by any program on disk at once. Mitigation: treat the disk as another replica with its own id and test it as one.
- **History grows without bound.** Every keystroke of every agent is kept. Mitigation: decide compaction rules in A0, and measure a month of real use before A9 depends on full history.
- **Chasing a moving target.** Delta is in beta and changes weekly. Mitigation: copy the model (store, worktree, thread, review), not the menus.
- **Agents running unattended are a security surface.** Mitigation: phase A13's first items are part of A4, not an afterthought.

## Sources

Read on 2026-12-07. Titles are given with their address so the exact behaviour can be checked.

### Delta

- Home page, DeltaDB, CLI, roadmap, pricing, download: delta.dev, delta.dev/deltadb, delta.dev/cli, delta.dev/roadmap, delta.dev/pricing, delta.dev/download.
- Concepts: delta.dev/docs/concepts/core-concepts, /docs/concepts/delta-and-git, /docs/concepts/worktrees.
- Agents: /docs/agents/threads, /docs/agents/review-and-sync, /docs/agents/agent-blame, /docs/agents/comments, /docs/agents/subagents, /docs/agents/terminals, /docs/agents/cloud-runners.
- Collaboration and safety: /docs/collaboration/collaborate-thread, /docs/privacy-and-security/agentic-safety.
- Not read, to read before the phase that needs them: /docs/agents/skills, /docs/agents/mcp, /docs/agents/models-and-providers, /docs/agents/claude-agent, /docs/agents/language-support, /docs/collaboration/delta-on-the-web, /docs/configuration/settings, /docs/configuration/keybindings, /docs/configuration/project-setup, /docs/cli/get-started, /docs/cli/build-a-plugin, /docs/privacy-and-security/security, /docs/privacy-and-security/data-storage, and the blog post on the future of version control linked from the DeltaDB page.

### Zed

- zed.dev/ai, zed.dev/acp.
- zed.dev/docs/ai: overview, agent-panel, parallel-agents, tools, external-agents, mcp, instructions, inline-assistant, edit-prediction, agent-settings, llm-providers.
- Not read: tool-permissions, agent-profiles, skills, terminal-threads.

### Background

- Seph Gentle, diamond-types (code) and "5000x faster CRDTs". DeltaDB says it is loosely based on diamond-types.
- Kleppmann et al., "A highly-available move operation for replicated trees" (paper). For the file-tree CRDT of phase A1.
- Agent Client Protocol and Model Context Protocol specifications.
- The reading list of PROMPT.md for CRDTs, Git and terminals still applies.
