# AI: the agent and inline completions

Wye has two AI features that use a language model:

- **The agent panel**: a conversation with an agent that can list, read and search the
  project's files and propose changes to them. Nothing is written to disk until you have
  reviewed the changes and saved the files.
- **Inline completions**: while you type, a short completion of the current line appears as
  grey "ghost text" after the cursor.

The model can be Anthropic's (the default), a local server that speaks the OpenAI chat
completions format (Ollama, llama.cpp and similar), or an external agent program that speaks the
Agent Client Protocol (ACP), such as Claude Agent.

Edit predictions, a separate feature that runs a model on your own machine and predicts the next
edit anywhere near the cursor, are described in [edit-predictions.md](edit-predictions.md).

Keys are written for macOS. On Linux, Cmd is Control.

## Setting up the key

Wye reads the API key **only** from an environment variable, by default `ANTHROPIC_API_KEY`
(the name is set by `ai.api_key_env`). A key written in `settings.json` is ignored. The key is
never logged or shown.

Start Wye through the 1Password CLI so that the key never sits in a file:

```sh
op run --env-file=.env.tpl -- wye .
```

where `.env.tpl` holds a reference, not the key:

```sh
ANTHROPIC_API_KEY=op://Company/Anthropic/api-key
```

Without a key, the agent panel says so and nothing is sent. A local server
(`"provider": "openai"` and similar) needs no key; if the variable is set, its value is sent as
a bearer token.

`https://` addresses are reached through the system's `curl`, which must be installed. The key
is handed to curl on a pipe, not on its command line.

## Using it

### The agent panel

Open it with Cmd+Shift+A, View > Agent Panel, or the spark icon in the status bar.

- Type in the field at the bottom. Enter sends, Shift+Enter starts a new line, Ctrl+C stops the
  agent's turn. A message sent while the agent works waits in the queue (see
  [Queued messages](#queued-messages)).
- The conversation streams in. Each tool call is one line, marked as running, done or failed.
  Under the line of an external agent's call comes what the call produced, cut after 20 lines,
  and each file it changed as a diff of up to 60 lines.
- Everything in the conversation is read as Markdown, your messages too: headings, bold,
  italic, strikethrough, `code`, lists and task lists, quotes, tables, rules, code blocks in
  the colors of their language, ```` ```diff ```` blocks with added lines in green and removed
  ones in red. A click on a link opens it: a web address in the browser, a file of the project
  (or `file://` path) in the editor.
- Pictures are drawn in the conversation, up to 14 lines high: a Markdown image of a file in the
  project or a whole path (an SVG too), the images and SVG files you sent with a message, under
  its list of what was attached, and the images an external agent sends (PNG, JPEG, GIF, WebP, at
  most 20 MB). Those are written to `$TMPDIR/wye-agent-images-UID`, named after their contents.
  An image at a web address is not fetched: its description is shown instead.
- What else an external agent sends shows as follows: a link to a resource as a link, an
  embedded resource as its text in a code block, audio as its type.
- The menu at the top, with the agent's name (**Wye Agent** for the model of the settings),
  chooses who is asked: the model of the settings, the completion model, or an external agent.
  Choosing starts a new thread. **+** next to it starts a new thread too. While the agent
  works, a button with a red square appears beside **+**: it stops the agent's turn.
- Under the field, at the right, is the model in use. Clicking it lists the models of that agent.
  An external agent that offers modes or other options shows them in the same row. A thread
  kept from an earlier run starts its external agent as soon as the panel shows it, so its
  models and options can be chosen before the first message.
- A line above the field shows what the thread used: input tokens (and how many were cached),
  output tokens, and the speed in tokens a second. For external agents it can also show the
  context used and the cost, when the agent reports them. A `~` marks an estimate.

### Threads

Any number of threads can be open at once, shown as tabs in the panel. When the tabs do not fit,
the strip starts late enough for the thread shown to be in it; Next Thread goes through all of
them. A thread that is not shown goes on working in the background. A tab shows what its thread
is doing: a ring of dots that turns while it works, and a still yellow `?` while an external
agent waits for your answer (the tab's title turns yellow too). The end of the conversation
says the same, with "Working" or "Waiting for your answer". With the panel out of view, the
spark icon in the status bar does it for every thread: it pulses towards the accent color while
one works, and turns yellow while one waits for an answer. Each thread has its own
message box: what is typed or attached in one stays there when you show another, and is dropped when the thread is closed. Right-click in
the panel for Copy, Copy Message, Copy Thread, Edit Message, Cancel Editing, New Thread, Next
Thread, Rename Thread…, Close Thread, Stop, Choose Model or Agent…, Send Next Queued Message Now, Edit Last Queued Message,
Remove Last Queued Message, Clear Queue, Review Changes, Accept All Changes, Reject All Changes,
and Inline Completions On/Off.

Threads are kept on disk and come back with the project, a thread that finished while you
looked elsewhere stays marked until you see it, and a thread can work in a git worktree of its
own: see [agent-threads.md](agent-threads.md). A conversation is sent whole with every request,
so a very long thread ends when the model's context is full.

### Queued messages

You do not have to wait for the agent to finish before writing the next message. A message sent
while the agent works is queued: it is listed over the field under **Queued**, and it joins the
conversation only when its turn comes. When the agent ends its turn, the first queued message is
sent, then the next one when that turn ends, and so on, in the order they were written. Files,
selections and images added to a message stay with it.

Each thread has its own queue, and a thread that is not shown goes through its queue in the
background. Wye Agent and external agents work the same way. With an external agent a message
can also be queued while the agent is still starting.

| To | Do |
| --- | --- |
| Queue a message | Send it (Enter) while the agent works |
| Send a queued message now | Click its arrow, or Cmd+Enter for the first one. The turn under way is stopped, the message is sent, and the others keep their order behind it |
| Change a queued message | Click it: it goes back into the field. The field must be empty. The context menu's Edit Last Queued Message takes the last one |
| Take one out | Click its cross, or Remove Last Queued Message in the context menu |
| Throw them all away | Clear Queue in the context menu |

The queue is **held** when a turn does not end well: after Stop, after an error, a refusal, an
answer cut off at the token limit, or the limit of steps. Nothing more is sent by itself, so
that a row of messages is not sent to a service that is failing or after you stopped the agent
to think. The line over the list then says "held". Press Enter in the empty field to send the
next queued message, or write a new message: it goes behind the queued ones, and the first of
them is sent. From then on the queue goes on as before.

A queued message that carried a file or a selection has them as text when it is edited: the
field then shows all of what was to be sent. A queued message with images cannot be edited; take
it out and write it again.

The limits: 32 messages can wait in one thread, the panel lists the first 4 and counts the
rest, and the queue is kept for the run only, like the conversation.

Notifications (below) are sent when the last queued message is done or the queue is held, not
between one queued message and the next.

### Notifications

When a thread finishes its turn, stops on an error, or an external agent begins to wait for an
answer, and Wye's window is not the active one, Wye tells you:

- The window asks for attention: on macOS the Dock icon bounces once, elsewhere the taskbar
  entry lights up until the window is active again.
- On macOS, when Wye runs as `Wye.app` (`make app`), the system shows a notification with the
  thread's name and what happened. macOS asks once whether Wye may show notifications; they
  are then managed in System Settings > Notifications. Clicking one brings Wye to the front.
  If Wye never appears there, the bundle was not signed by `make app` (a copy made before the
  signing step, or one whose files were changed afterwards): build it again. When macOS
  refuses, Wye writes the reason once to the system log (Console, process `wye`) and to
  stderr.

This holds for every thread, also those not shown. Nothing is said while the window is the
active one. `"ai.notify": false` turns it off.

`"ai.notify_sound"` adds the system's alert sound on the same occasions: `"when_hidden"` only
while the window is not the active one, `"always"` every time. The sound is macOS only.

### Your messages and the agent's

Your messages are in frames of the editor's background color, with a thin border; the agent's
answers, tool lines and notes are on the panel's own background, without a frame. Each of your
messages has a blank line more above it, so a turn starts where a frame is.

### Changes of the agent's settings

When you change a setting of the agent in the middle of a conversation, the conversation says
so where it happened, in dim text between two rules: `Switched to Fast` for another model of an
external agent, `Mode: Auto` or `Thinking on` for one of its options, `Permission mode: plan`
for the thread's permission mode. The mark is kept with the thread and is part of what Copy
Thread copies.

While nothing was said after it, **Undo** stands beside the mark. Clicking it, or Undo Agent
Change (`agent-undo-change`) in the Agent menu and the panel's context menu, sets the value
back and removes the mark. Changing the same setting again before anything is said rewrites
the mark instead of adding one, and choosing the first value again removes it.

Nothing is marked in a thread where nothing was said yet. Choosing another agent, or another of
Wye's own models, starts a new thread and marks nothing.

### Editing a message you sent

With Wye's own agent, a message already sent can be changed and sent again:

| To | Do |
| --- | --- |
| Edit a message | Point at its frame and click **Edit** on its top edge, or right-click it and choose Edit Message. From the command palette, `agent-edit-message` edits your last message |
| Send it again | Enter. The message takes the place of the old one: everything after it (answers, tool calls, later messages) leaves the thread, and the agent answers again from there |
| Leave it as it was | Escape, or Cancel Editing in the context menu. The thread does not change |

While a message is edited its frame is drawn in the accent color, what would be dropped is
greyed, and a line over the field says `Editing · Enter resends · Esc cancels`. The field
must be empty to start editing. The text put back in the field is all of what was sent, so a file
that was attached is there as text. A turn under way is stopped when the edited message is sent;
queued messages stay in the queue, behind it.

Changes the agent proposed in the turns that are dropped stay in the editor, to review as
before. A message with images cannot be edited. External agents (ACP) cannot take a turn back,
so their messages cannot be edited: the frame does not light up and Edit Message says so.

### Copying the conversation

The text of the conversation can be selected with the mouse and copied:

| To | Do |
| --- | --- |
| Select text | Drag over it. Past the top or the bottom of the list, the list scrolls |
| Select a word, a whole message | Double-click, triple-click |
| Extend the selection | Shift-click |
| Copy the selection | Cmd+C, or Copy in the panel's context menu |
| Copy one message | Right-click it, then Copy Message. Without a message under the pointer, or from the command palette, the agent's last answer is copied |
| Copy the whole thread | Copy Thread in the panel's context menu |

A selection is copied as the panel shows it, without the Markdown marks: lines wrapped by the
panel whole again, messages apart by a blank line, tool lines one under the other. Copy Message
copies the message as it was written, Markdown included. Copy Thread writes Markdown: your messages under `## You`, the agent's under
`## Agent`, tool calls as a list (a failed one marked `(failed)`, what it produced under it), what an external agent thinks
aloud as a quote, errors after `**Error:**`.

Cmd+C copies the selection of the conversation when there is one, and otherwise what is selected
in the message box. A click in the message box, or showing another thread, drops the selection.

### Adding context to a message

What you add shows as a chip above the text of the message, with a cross to take it out again.
A click on the chip of a file, a selection or pasted text goes to that file, with the lines it
is of selected (`agent-open-attachment` does it for the last one added).

- **A selection**: Add to Agent Thread in the editor's context menu (`agent-add-selection`). It
  adds the selection, or the cursor's line, with its file name and line numbers.
- **Text pasted from a file**: copy a selection in an editor (Cmd+C) and paste it in the
  message field (Cmd+V). It is added as its file and lines (`main.c:3-5`) instead of being
  typed in, as Add to Agent Thread would add it, whether it is a word or many lines. Paste as
  Text in the panel's context menu (`agent-paste-as-text`) pastes the text itself.
- **A file**: drop it on the panel from the Finder, drag it from the file tree, choose Add to
  Agent Thread in the file tree's context menu (`agent-add-tree-file`), or run `agent-add-file`
  from the command palette to pick one of the project's files.
- **Images** (PNG, JPEG, GIF, WebP): added the same way as files, or pasted with Cmd+V
  (`paste`) in the message field when the clipboard holds a picture and no text: a screenshot
  copied with Cmd+Ctrl+Shift+4, or an image copied in a browser or Preview (a TIFF is turned
  into a PNG). A file copied in the Finder is not pasted as its icon. At most 8 per message and
  5 MB each. Only the Anthropic provider and external agents that accept images can take them;
  local models cannot.
  A pasted picture is kept as `pasted-<hash>.png` in an `images` folder beside the project's
  threads (`<config>/threads/<hash>/images`), so the conversation can draw it later too.
  Once the message is sent, each image is drawn under it, and so is an SVG file, which goes to
  the model as text. Other files are shown by their path only. A picture is drawn while its file
  is still on disk, also in a thread from an earlier run.
- **Review comments**: Git > Send Review Comments to Agent (`review-send-comments`) adds the
  comments of the current review to the next message. See [review.md](review.md).
- **Lines of a review**: `alt-cmd-q` (`review-ask`) in the review adds the lines selected, as a
  diff, to the next message of the review's own thread. See
  [Review with the agent](review-agent.md).

Text added to one message is limited to 64 KB. A project file that does not fit goes by path
instead (its chip says "by path"): the message asks the agent to read it with its tools. Only
text and images can be added; other binary files are refused.

### Proposed changes and the "Agent Changes" tab

When the agent edits a file, the change goes into the file's buffer, not to disk. The file opens
as a tab with the new text, unsaved. For each file the agent touched, Wye keeps the text from
before, and the changes to review are the difference between the two.

- **Review Changes** (`agent-review-changes`) opens one tab, **Agent Changes**, with every
  changed part of every file: old lines in red, new in green. You can edit the text in it.
- **Alt+Cmd+Y** (`agent-accept-change`) accepts the change at the cursor and moves to the next.
  **Alt+Cmd+N** (`agent-reject-change`) rejects it, putting the old lines back. These work in the
  Agent Changes tab and in the file's own tab. A review is a row of these two keys.
- **Accept All** and **Reject All** (`agent-accept-all`, `agent-reject-all`) do the rest at once.
- Rejecting is one undo step in the file.

Accepted changes are still only in the editor: **save the files as usual** to write them.
Proposed changes stay when you start a new thread.

The agent can also propose **deleting a file** or giving it **a new name** (which may be in
another folder). Nothing happens on disk until you accept it, and both are reviewed with the
other changes:

- A file proposed for deletion shows in Agent Changes with all its lines in red under the
  header `path  deleted`. Accepting it (Alt+Cmd+Y on it, or Accept All) moves the file to the
  Trash, as Move to Trash in the file tree does, and closes its tabs, with whatever was proposed
  in them. Rejecting it leaves the file as it is. If the agent writes the file again after
  proposing to delete it, the deletion is taken back.
- A new name shows as the header `old → new` over the file's first lines (or over its changed
  parts, when the agent also edited it). Alt+Cmd+Y on a changed part accepts that part; on any
  other line of the file it accepts the new name. Accepting moves the file on disk, making the
  folders it needs, and its tabs follow it with their unsaved text; language servers are told,
  as for a rename in the file tree. Rejecting keeps the name, and the edits stay to review.
- Until you accept, the file is on disk under its old name. The agent can read and edit it
  under either name.

The panel counts them: "Proposed: 2 files, 1 deleted, 1 renamed".

### Actions, keys and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `agent-panel` | Cmd+Shift+A | View > Agent Panel | Show or hide the agent panel |
| `agent-send` | Enter (in the field) | | Send the message |
| `newline` | Shift+Enter (in the field) | | A new line in the message |
| `agent-stop` | Ctrl+C (in the field) | Panel context menu: Stop | Stop the agent's turn |
| `agent-copy` | Cmd+C (in the panel) | Panel context menu: Copy | Copy the selected text of the conversation, or else of the message box |
| `agent-copy-message` | | Panel context menu: Copy Message | Copy the message under the pointer, or the agent's last answer |
| `agent-copy-thread` | | Panel context menu: Copy Thread | Copy the whole thread as Markdown |
| `agent-edit-message` | | Panel context menu: Edit Message; Edit on a message's frame | Put a message you sent back into the field, to send it again in its place |
| `agent-edit-cancel` | Escape (in the field) | Panel context menu: Cancel Editing | Stop editing a message sent; otherwise Escape's usual `cancel` |
| `agent-queue-send-now` | Cmd+Enter (in the field) | Panel context menu: Send Next Queued Message Now | Stop the turn and send the first queued message |
| `agent-queue-edit` | | Panel context menu: Edit Last Queued Message | Put the last queued message back into the field |
| `agent-queue-remove` | | Panel context menu: Remove Last Queued Message | Take the last queued message out of the queue |
| `agent-queue-clear` | | Panel context menu: Clear Queue | Throw away every queued message of the thread |
| `agent-new-thread` | | Panel context menu: New Thread | Start a new thread |
| `agent-next-thread` | | Panel context menu: Next Thread | Show the next thread |
| `agent-rename-thread` | | Panel context menu: Rename Thread… | Rename the thread shown |
| `agent-close-thread` | | Panel context menu: Close Thread | Close the thread shown |
| `agent-choose-model` | | Panel context menu: Choose Model or Agent… | Choose the model or the external agent |
| `agent-add-selection` | | Editor context menu: Add to Agent Thread | Add the selection to the next message |
| `agent-add-tree-file` | | File tree context menu: Add to Agent Thread | Add the file to the next message |
| `agent-add-file` | | | Pick a project file to add to the next message |
| `agent-paste-as-text` | | Panel context menu: Paste as Text | Paste the clipboard in the message field as text, also when it is lines copied from a file |
| `agent-open-attachment` | | A click on a chip; panel context menu: Go to Last Attachment | Go to the file an attachment is of, its lines selected |
| `agent-remove-attachment` | | Panel context menu: Remove Last Attachment | Remove the last thing attached to the next message (the × of a chip removes that one) |
| `agent-sign-in` | | Agent > Sign In to Agent…; panel context menu | Ask how to sign in to the external agent in use, with the ways it offers |
| `agent-options` | | Panel context menu: Agent Options… | List the options of the external agent in use: choosing one flips an on/off option, or lists its values |
| `agent-undo-change` | | Agent > Undo Agent Change; panel context menu | Take back the last change of the agent's model, option or permission mode, while nothing was said after it |
| `agent-review-changes` | | Panel context menu: Review Changes | Open the Agent Changes tab |
| `agent-accept-change` | Alt+Cmd+Y (editor) | | Accept the proposed change at the cursor |
| `agent-reject-change` | Alt+Cmd+N (editor) | | Reject the proposed change at the cursor |
| `agent-accept-all` | | Panel context menu: Accept All Changes | Accept every proposed change |
| `agent-reject-all` | | Panel context menu: Reject All Changes | Reject every proposed change |
| `accept-inline-completion` | Tab (ghost text shown) | | Take the completion |
| `dismiss-inline-completion` | Escape (ghost text shown) | | Drop the completion |
| `toggle-inline-completions` | | Panel context menu: Inline Completions On/Off | Turn completions on or off for this run |
| `review-send-comments` | | Git > Send Review Comments to Agent | Add review comments to the next message |

All of them can be rebound in `keymap.json` (contexts `agent` for the field, `ghost` while a
completion is shown, `editor`); see [keymap.md](keymap.md).

### Inline completions

When you pause typing (about 0.35 seconds) in a project file, Wye asks the completion model for
the rest of the line. The answer appears greyed after the cursor. Tab takes it, Escape drops it.
Typing what it says keeps it; typing anything else drops it.

A completion is at most one line. It is asked for only when there is a single cursor and no
selection, in files of the project that the ignore rules do not leave out. It sends the file's
name and the text around the cursor: up to 6 KB before and 1 KB after.

Completions are off while edit predictions are on. `"inline_completions": false` turns them off;
`toggle-inline-completions` turns them off or on for the current run.

## The agent's tools

The built-in agent (Wye Agent) has seven tools, and an eighth in a folder you trusted:

| Tool | What it does |
| --- | --- |
| `list_files` | List the project's files, or those under a folder |
| `read_file` | Read a file as it is in the editor (unsaved changes included), or a range of lines |
| `search` | Search every file of the project; text or regular expression, optional globs |
| `edit_file` | Replace an exact piece of text in a file: a proposed change |
| `write_file` | Propose the whole text of a file, new or existing |
| `delete_file` | Propose deleting a file (to the Trash when you accept) |
| `rename_file` | Propose a new name or folder for a file |
| `run_command` | Run a command with `/bin/sh` in the thread's folder; only in a trusted folder |

The first seven never ask for approval, because none of them changes anything on disk or runs a
program: reading is confined to the project, and writing, deleting and renaming only make
proposed changes for you to review. `run_command` waits for your yes unless the thread's permission mode says otherwise, and
runs confined by a sandbox where the system has one; in plan mode only the tools that read are
offered. See [agent-threads.md](agent-threads.md#commands-permission-modes-and-plan-mode).

Every path is confined to the project folder (the thread's worktree, for a thread in one): no
`..`, nothing inside `.git`, no symbolic link that leads outside, and no file that the project's
ignore rules leave out. Only files are deleted or renamed, never folders, and a new name cannot
be that of a file that exists or go through a file.

A request that fails for a passing reason is retried up to three times. One message may lead to
at most 60 requests.

### Project rules

Wye Agent follows the project's rules file, the instructions a project writes for coding
agents. Wye looks at the top of the project folder (of the worktree, for a thread in one) for
these names, in this order, and uses the first one it finds:

1. `.rules`
2. `.cursorrules`
3. `.windsurfrules`
4. `.clinerules`
5. `.github/copilot-instructions.md`
6. `AGENT.md`
7. `AGENTS.md`
8. `CLAUDE.md`
9. `GEMINI.md`

The file is quoted in the agent's instructions, in plan mode too, and read again for every
request, so an edit to it counts from the next one. The panel names it over the message box
("Rules: AGENTS.md"). At most 64 KB of it is sent, cut at the end of a line; the agent is told
when it was cut. A folder of that name, a link that leads out of the project, or a file that is
not UTF-8 text is passed over. The file is text for the model to read: Wye runs nothing it says,
and the agent is told that your requests come first. It goes to the agent's provider like the
files the agent reads, even when the ignore rules leave it out. `"ai": {"project_rules": false}`
turns this off. External agents read their own rules files themselves: Wye does not add them.

## MCP servers

Model Context Protocol servers give the agent more tools. Each one is a program that Wye starts
and talks to over its standard input and output. Their tools are offered to Wye Agent under the
name `server__tool`.

- Servers are named in your own `settings.json`, under `mcp_servers`. At most 8 are started.
- They start when the settings are read (and again when `mcp_servers` changes), in the project
  folder.
- Their tool calls run **without asking you**. Only configure servers you trust.

## External agents (ACP)

An external agent is a program of its own that speaks the Agent Client Protocol. It does its own
thinking and brings its own tools. Wye shows what it says, lends it the project's files, and
turns what it writes into proposed changes, with the same confinement to the project.

- **Claude Agent** is always in the list, unless an entry in `agents` has that name. The first
  time you choose it, Wye uses `claude-agent-acp` from your `PATH` if there is one; otherwise it
  downloads it from its GitHub releases into the data folder and checks its SHA-256. The download
  happens only when `download_language_servers` is true (the default). It uses your own Claude
  Code sign-in.
- Other agents are listed in `agents` in your settings, as many as you like.
- When an external agent asks permission before doing something, Wye shows the question with the
  agent's own options.
- In a folder you trusted, Wye lends it terminals: its commands run as `run_command`'s do, under
  the thread's permission mode.
- What an external agent reads and where it sends it is up to that program, not Wye.

### Signing in to an external agent

An agent that keeps an account of its own, as Claude Agent does, refuses to open a session or
to answer when nobody is signed in, or when the sign-in has expired. The conversation then
says "Authentication required", and Wye asks how to sign in, with the ways the agent offers:
for Claude Agent, Claude Subscription and Anthropic Console.

- A way that is a command of the agent's (both of Claude Agent's are) runs in a terminal of
  the dock, where it opens the browser or asks what it needs. When it ends with success the
  agent goes on by itself: the session that was refused is opened, and a message you had
  written meanwhile is sent. When it fails, or you close the terminal, Wye says so and asks
  again.
- Any other way is carried out by the agent itself, on Wye's request.
- Closing the question leaves the agent waiting. The next message you send asks again, and so
  does Sign In to Agent… in the Agent menu and the panel's context menu (`agent-sign-in`),
  which also serves to sign in again or to another account at any time.

## Settings

All keys are optional. They are read from your own `settings.json` (see
[settings.md](settings.md)); Wye has no per-project settings, so a repository cannot add a
server or an agent.

```jsonc
{
    "ai": {
        // "anthropic" (default), or "openai", "openai-compatible" or "ollama", which all mean
        // the chat completions format of a local server. Any other value means "anthropic".
        "provider": "anthropic",
        // The agent's model. Default: "claude-fable-5-2" for anthropic. For the other
        // providers there is no default: give the name the server uses.
        "model": "claude-fable-5-2",
        // The model of inline completions. Default: "claude-haiku-5-5" for anthropic;
        // for the other providers, the same as "model".
        "completion_model": "claude-haiku-5-5",
        // Default: "https://api.anthropic.com" for anthropic,
        // "http://localhost:11434/v1" (Ollama) for the others. A trailing "/" is removed.
        "base_url": "https://api.anthropic.com",
        // The environment variable the key is read from: letters, digits and "_".
        // Default: "ANTHROPIC_API_KEY" for anthropic, "OPENAI_API_KEY" for the others.
        "api_key_env": "ANTHROPIC_API_KEY",
        // Effort asked of the agent's model: "low", "medium", "high", "xhigh", "max",
        // or "" to send none (the model's default). Anthropic only. Default: "".
        "effort": "",
        // Let Anthropic answer with another model when the first one declines a request.
        // Only for the agent, only with base_url https://api.anthropic.com.
        // Default: true.
        "refusal_fallback": true,
        // Output tokens of one answer, 256..128000; a value outside keeps the default.
        // Default: 64000 for anthropic, 8192 for the others.
        "max_tokens": 64000,
        // Tell you when a thread finishes or asks while Wye's window is not the active
        // one: true or false. Default: true.
        "notify": true,
        // The system's alert sound when a thread finishes or asks: "never", "when_hidden"
        // (only while the window is not the active one) or "always". Any other value means
        // "never". Default: "never".
        "notify_sound": "never",
        // Threads, commands and modes: see agent-threads.md.
        "notify_command": ["terminal-notifier", "-message", "{title}: {event}"], // default: none
        "keep_threads": true,        // default: true
        // Wye Agent follows the project's rules file (AGENTS.md...): true or false. Default: true.
        "project_rules": true,
        "permission_mode": "ask",    // "ask", "auto" or "plan"; default: "ask"
        "command_network": false,    // default: false
        "command_timeout": 600,      // seconds, 1..600; default: 600
        "allowed_commands": [],      // lists of words, such as "make test"; default: []
        "denied_commands": [],       // default: []
    },

    // Ghost-text completions while typing. Default: true.
    "inline_completions": true,

    // MCP servers for the agent, by name (at most 8).
    "mcp_servers": {
        "github": {
            // The program and its arguments, a list of strings. Required.
            "command": ["npx", "-y", "@modelcontextprotocol/server-github"],
            // Environment variables added for it. A value starting with "$" is read from
            // Wye's own environment (and left out when that variable is not set); any other
            // value is given as written. Default: none.
            "env": { "GITHUB_PERSONAL_ACCESS_TOKEN": "$GITHUB_TOKEN" },
        },
    },

    // External agents (Agent Client Protocol), by name, chosen in the agent panel.
    // "Claude Agent" is always there as well, unless an entry here has that name.
    "agents": {
        "Gemini CLI": {
            "command": ["gemini", "--experimental-acp"],  // required, a list of strings
            "env": { "GEMINI_API_KEY": "$GEMINI_API_KEY" }, // as for "mcp_servers"
        },
    },

    // Used for Claude Agent: whether Wye may download claude-agent-acp when it is not in
    // PATH (the same setting allows language server downloads). Default: true.
    "download_language_servers": true,
}
```

Secrets for MCP servers and agents should come through `"$NAME"` references, so that they can
be supplied by `op run` like the API key:

```sh
# .env.tpl
ANTHROPIC_API_KEY=op://Company/Anthropic/api-key
GITHUB_TOKEN=op://Company/GitHub/token
```

The model chosen in the panel lasts for the run; Wye does not rewrite `settings.json`.

## What leaves the machine

- To the provider at `base_url`: what the agent's tools read (file names, files it opens, search
  results), the project's rules file, and what you add to a message. For completions, the file's name and the text around
  the cursor.
- Files that the project's ignore rules leave out, where keys and passwords tend to live, are
  not listed, read, searched or completed in by Wye.
- MCP servers and external agents are programs of their own: what they read and where they send
  it is up to them.

## Limits

- Signing in to an external agent is the agent's own: Wye only runs the command the agent
  names, or sends its request, and never sees or keeps the account. An agent that names no way
  of signing in says "Authentication required" and has to be signed in with its own program.
  Each thread asks for itself: a sign-in made in one does not wake another that was refused,
  where Sign In to Agent… asks again. A message that was refused
  because the sign-in had expired is not sent again by itself. In a remote project the
  command runs where terminals run. Checked with a scripted agent, and the ways Claude Agent
  0.115 offers were read from it; a real sign-in to Claude was not carried out from Wye.

- Text pasted from a file is recognised only when they were copied in this window, from one selection
  of one file, and are still what the clipboard holds: text cut, copied with several cursors,
  copied as a whole line without a selection, or copied in another program is pasted as text.
  The lines are those the file had when it was copied: a click on the chip selects the lines
  that have those numbers now, which are others when the file was edited above them since. A
  picture and review comments have no file to go to. Text pasted in the message field is put
  on one line.

- Tried only against scripted stand-ins of the model, MCP servers and external agents, not
  against the real services.
- `curl` must be installed for `https://` addresses.
- System notifications exist only on macOS and only when Wye runs as `Wye.app` built by
  `make app`, which signs it; started from a terminal, or on Linux, only the Dock icon or the
  taskbar entry asks for attention. The alert sound is macOS only. Nothing is said while the
  window is active, even when the agent panel is closed.
- A completion is one line, only in files of the project.
- The review cannot tell the agent's edits from your own made afterwards in the same file: both
  show as proposed changes until accepted. Proposed changes are kept for the run only.
- A new file whose changes were all rejected stays open as an empty unsaved tab. The folders of
  a new file are made when its change is accepted.
- The agent runs commands only in a trusted folder ([agent-threads.md](agent-threads.md)). It
  deletes and renames only files, one at a time, never folders. A rename or deletion the person
  makes in the file tree while one is proposed is not followed by the proposal.
- Only one rules file is used, from the top of the folder: rules files in subfolders, and the
  person's own rules for every project, are not read.
- A long thread is not summarised: the whole conversation is sent with every request, and a
  thread ends when the model's context is full.
- Over the conversation the pointer stays an arrow, not a text cursor.
- A change of the agent's settings is marked only when you make it in Wye: a model or mode the
  external agent changes by itself is not. A change can be undone only while its mark is the
  last thing in the conversation. When an external agent refuses a change after accepting the
  request, the mark stays and an error follows it. An external agent that loads its own session
  when a thread comes back tells the conversation again without the marks. The mark's drawing
  and its Undo button under the mouse are checked by eye, not by a test; the tests use the
  action and the menu.
- A queued message cannot be put into the turn under way: it waits for the turn to end, or
  stops it (Send Now). Queued messages cannot be reordered, except by sending one now.
- With an external agent, Send Now sends the message when the agent has answered that it
  stopped; an agent that never answers keeps the message waiting.
- An MCP tool call that never answers holds the turn until Stop.
- The token speed of an external agent is always an estimate.
