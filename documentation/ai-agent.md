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
  A click on a picture opens its file in a tab, at its full size and with the zoom of the
  image viewer (`agent-open-image`; see [Previews](previews.md)).
- What else an external agent sends shows as follows: a link to a resource as a link, an
  embedded resource as its text in a code block, audio as its type.
- The menu at the top, with the agent's name (**Wye Agent** for the model of the settings),
  chooses who is asked: the model of the settings, the completion model, or an external agent.
  Choosing starts a new thread. **+** next to it starts a new thread too.
- A round button stands in the message box, at the end of its first line. While the agent is
  idle it is **Send**, an arrow, in the accent color once there is something to send: a click
  sends the message, as Enter does. While the agent works it is **Stop**, red with a square in
  it: a click stops the agent's turn, as Ctrl+C in the field does. The text you type makes
  room for it.
- Under the field, at the right, is the model in use. Clicking it lists the models of that agent.
  An external agent that offers modes or other options shows them in the same row. An option
  that is only on or off shows as an icon where Wye has one that says what it does, in the
  accent color on a light fill while it is on: a sight for Follow (the editors keep the agent
  in view), a bolt for an option named after speed (Fast mode), one node over three for
  Ultracode (work handed out to several agents). The pointer over an icon shows its name and
  whether it is on. An on/off option Wye has no icon for keeps its name, lit while it is on.
  A thread
  kept from an earlier run starts its external agent as soon as the panel shows it, so its
  models and options can be chosen before the first message.
- In the same row, left of the permission mode, is the branch the thread works on: the
  project's, dim, or that of its worktree, lit, also a worktree its agent made by itself. The
  pointer over it says the folder; a click opens a worktree in a new window. See
  [Where a thread works](agent-threads.md#where-a-thread-works).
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
the panel for Copy, Copy Message, Copy Code Block, Copy Thread, Edit Message, Cancel Editing, New Thread, Next
Thread, Rename Thread…, Close Thread, Stop, Choose Model or Agent…, Follow Agent On/Off, Send Next Queued Message Now, Edit Last Queued Message,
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
| Change a queued message | Click it: it goes back into the field, its pictures as attachments under their names. The field must be empty. The context menu's Edit Last Queued Message takes the last one |
| Take one out | Click its cross, or Remove Last Queued Message in the context menu |
| Throw them all away | Clear Queue in the context menu |

The queue is **held** when a turn does not end well: after Stop, after an error, a refusal, an
answer cut off at the token limit, or the limit of steps. Nothing more is sent by itself, so
that a row of messages is not sent to a service that is failing or after you stopped the agent
to think. The line over the list then says "held". Press Enter in the empty field to send the
next queued message, or write a new message: it goes behind the queued ones, and the first of
them is sent. From then on the queue goes on as before.

A queued message that carried a file or a selection has them as text when it is edited: the
field then shows all of what was to be sent. Its images, PDF files and other files sent as
themselves go back as attachments, under the names they were sent with.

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

### When things were said

The conversation says when each part of it happened, from the clock of the computer Wye runs
on:

| Where | What it says | Under the pointer |
| --- | --- | --- |
| Above the first message of each day, centred between two rules | `Today`, `Yesterday`, or the day, `Monday 14 December`, with the year when it is not this one | The whole date and time |
| Where nothing was said for 30 minutes or more, the same way | How long it was quiet: `2 h 19 min later` | The whole date and time of what follows |
| Above each of your messages, at the left of its frame | The time it was sent: `19:03` | The whole date and time |
| Under the last note of each answer, at the right | When the agent was done and how long the turn took from your message: `19:04 · 36 s` | The whole date and time, and the length |
| A note of the agent's (an answer, a thought, a tool call) | Nothing | When it began, at the right of its first row: `19:03:29`; a call that ended also how long it ran, `19:03:29 · 27 s` |

Lengths are said as `0.4 s` under ten seconds, then `41 s`, `3 min`, `2 h 5 min`, `3 days`. The
times are kept with the thread and come back with it. While the agent is at work, the turn has
no end yet: its mark is drawn once the turn is over.

### Changes of the agent's settings

When you change a setting of the agent in the middle of a conversation, the conversation says
so where it happened, in dim text between two rules: `Switched to Fast` for another model of an
external agent, `Mode: Auto` or `Thinking on` for one of its options, `Permission mode: plan`
for the thread's permission mode, `Follow on` or `Follow off` for following the agent, also
when it ends because you did something in the editors or starts with a message under
`"ai": {"follow": true}`. The mark is kept with the thread and is part of what Copy Thread
copies.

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
before. A message with images or other files sent as themselves cannot be edited. External agents (ACP) cannot take a turn back,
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
| Copy a code block | Point at it: **Copy** shows at its top right, and a click copies its code without the fences (the button says Copied a moment). Or right-click it and choose Copy Code Block. From the command palette, `agent-copy-code` copies the last code block of the agent's last answer |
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
  from the command palette to pick one of the project's files. A text file goes as its text;
  a picture, a PDF or any other file that is not text goes as itself (see the next two items).
- **Images** (PNG, JPEG, GIF, WebP): added the same way as files, or pasted with Cmd+V
  (`paste`) in the message field when the clipboard holds a picture and no text: a screenshot
  copied with Cmd+Ctrl+Shift+4, or an image copied in a browser or Preview (a TIFF is turned
  into a PNG). A file copied in the Finder is not pasted as its icon. At most 8 per message and
  5 MB each. Only the Anthropic provider and external agents that accept images can take them;
  local models cannot.
- **PDF files and other files that are not text**, added the same way as files. Wye tells
  the type by the file's first bytes, else by its extension (PDF, WAV, MP3, OGG, FLAC, Word,
  Excel and PowerPoint documents, OpenDocument files, ZIP archives, and others; a type it does
  not know goes as `application/octet-stream`). What takes what:

  | Who answers | What it takes as itself |
  | --- | --- |
  | Wye Agent with an Anthropic model | Images and PDF files: a PDF is sent as a document, titled with its file's name, which the model reads page by page, its text and its pictures |
  | An external agent (Claude Agent...) | Images when it says it takes them; sounds as audio when it says it takes audio; any file, PDF included, as a resource embedded in the message, with its bytes and its address (`file://` and its path), when it says it takes those (`embeddedContext`) |
  | Wye Agent with a local model | Nothing but text |

  A file that the one answering does not take is not attached: the status bar says what it
  is and who would take it. At most 8 images and files in one message, 20 MB each for a file
  other than a picture. The conversation shows the file by its name, in the list under the
  message.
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

**Mentions.** Type `@` at the start of the message or after a space (in a word, as in an
address of mail, it stays text) and a list opens, with four tabs (Tab and Shift+Tab go from one
to the next):

| Tab | What is added |
| --- | --- |
| Files | A file of the project, as Add File adds it |
| Symbols | A function, type or other symbol of the files that are open (by their outline), with its lines |
| Threads | Another thread of the project: its conversation, as Copy Thread writes it (the last 64 KB) |
| Rules | A rule of your rules library (see below) |

Type to narrow the list, Enter to choose: the thing is attached (a chip) and its name takes the
`@`'s place in the message (`look at @src/main.c`). Escape leaves the `@` as it is. An address
typed in the list (`https://...` or `http://...`) is fetched instead: the page comes as text,
its headings, lists, links and code kept, its scripts, styles and navigation left out, at most
64 KB of it, under its title. `agent-mention` opens the list from the palette or the Agent
menu; `agent-mention-symbol`, `-thread` and `-rule` open it at that tab.

**Slash commands.** Type `/` as the first character of the message and a list of commands
opens; the one chosen adds what it says, and the `/` is taken out of the message:

| Command | Adds |
| --- | --- |
| `/file` | A file of the project (the Files tab of the mentions) |
| `/selection` | The selection of the file in front, or its cursor's line, as Add to Agent Thread does |
| `/tab` | The file in front |
| `/symbols` | The outline of the file in front: its symbols and their lines |
| `/diagnostics` | The errors and warnings the language servers report for the project, one a line |
| `/terminal` | What the terminal of the dock in front shows (the last 64 KB) |
| `/now` | The date, the time and the time zone |
| `/fetch` | A web page, asked for by its address |
| `/rule` | A rule of your library |
| `/thread` | Another thread's conversation |

Elsewhere in a message `/` is a `/`. `agent-slash-command` opens the list from anywhere.

Text added to one message is limited to 64 KB. A project file that does not fit goes by path
instead (its chip says "by path"): the message asks the agent to read it with its tools. Files
that are not text go as themselves, as described above, to whoever takes them.

### Checkpoints

Before each message you send, Wye keeps what the files the agent then changes were: when it
first changes one while working on your message, the file's text, whether it existed, and the
deletion or new name already proposed for it. **Restore Checkpoint** (`agent-restore-checkpoint`,
in the panel's context menu on one of your messages, and in the Agent menu for your last one)
puts every file the agent changed since that message back as it was then: texts, files it made
(emptied, as a rejected new file is), deletions and new names it proposed. The conversation
stays as it is; edit the message (Edit Message) to send it again differently. The restored text
is an edit of each file, which undo takes back, and the files are not saved: save them as
usual. A message after which nothing was changed restores nothing, and says so.

Checkpoints are kept for the thread while Wye runs. Once a checkpoint is restored, it and those
of the later messages are forgotten, since the files are now as they were before all of them;
sending an edited message again forgets those of the messages it replaces. At most 256
checkpoints and 64 MB of text are kept for a thread; past that a file changed is not kept, and
a restore says that some files could not be put back.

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

### Following the agent

![An agent followed: the editor went to the lines it wrote, which are tinted, marked in the gutter and labelled AGENT · writing](screenshots/agent-follow.png)

A file the agent writes opens behind the tab you are looking at. Two things show where it
works.

**The mark of where it is.** In each file, the lines the agent last wrote are tinted in the
accent color for two seconds (`ai.change_highlight_ms`), and marked with a thin bar in the
gutter, beside the bar of git's changes. A label at the end of the first of them says
`AGENT · writing`. While the editors follow the agent, the lines it reads are marked the same
way, more lightly and without the bar, with the label `AGENT · reading`. The place the agent
was at last stays faintly tinted, with its label, until it goes elsewhere or finishes its
answer. The bar of a change proposed through Wye stays while the file has a change left to
review, and goes when the last one is accepted or rejected. The mark is kept as anchors in the
text: lines typed above it move it down with the text it is on. Where the agent only took text
out, the mark is the line it was taken from.

It does not matter which agent it is:

- Wye Agent proposes its changes through Wye and reads with `read_file`, from the line it asks
  for and as many lines as it asks.
- An external agent that asks Wye to read and write files (`fs/read_text_file`,
  `fs/write_text_file`) is marked at what it reads and proposes.
- An external agent that writes files itself, as Claude's adapter does, only says where it
  works, with the `locations` of its tool calls, and their `kind`: `read`, or `edit`,
  `delete`, `move` for a change. A call that shows a diff is a change of the diff's file,
  whatever its kind, and is gone to even without locations. While the agent answers, what
  changes on disk in the file it said it changes is marked as its doing, as soon as Wye reads
  the file again; a file it made is marked whole. A file it reads is marked from the line it
  names to the end.

**Follow.** Follow Agent On/Off (`agent-follow`; the sight icon under the message box, lit
while it is on; the Agent menu and the panel's context menu) makes the editors go where the
agent of the thread shown goes:

- to each file it writes, the cursor where the new text starts (for an agent that writes on
  disk itself, first where it says it is about to write, then where the text changed);
- to each file it proposes to delete or rename;
- to each file it reads, at the first line it asked for. Wye Agent reads with `read_file`. An
  external agent says where it is with the `locations` of each tool call (the last one that
  names a file is used) and with the files it asks Wye for.

The keyboard stays where it is, so you can go on writing to the agent or in a terminal.
Following ends as soon as you do something in the editors: a key or typing there, a click or
the wheel anywhere but in the agent's panel. The status bar says "no longer following the
agent", and the conversation is marked `Follow off` with **Undo** beside it, which starts it
again (see [Changes of the agent's settings](#changes-of-the-agents-settings)). Writing to
the agent, choosing in a list such as the command palette, a key that takes the keyboard to
another panel, and a click or key that asks the agent something (Resolve with Agent above a
conflict) do not end it. With `"ai": {"follow": true}` following is
on from the start, and comes back with each message you send.

It works the same whatever the agent was asked: a message of yours, a comment of a review, or
Resolve with Agent above a merge conflict ([git.md](git.md#merge-conflicts)), where the
resolution it writes is marked in the file like any other change.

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
| `agent-copy-code` | | Panel context menu: Copy Code Block; the Copy button over a code block | Copy the code of a block of the conversation: the one pointed at, else the last one of the agent's last answer |
| `agent-open-image` | | Panel context menu: Open Image; a click on a picture | Open a picture of the conversation in a tab, where it can be zoomed: the one clicked or pointed at, else the last one of the conversation |
| `agent-undo-change` | | Agent > Undo Agent Change; panel context menu | Take back the last change of the agent's model, option or permission mode, while nothing was said after it |
| `agent-mention` | `@` in the message box | Agent > Mention…; panel context menu | List files, symbols, threads and rules to add, or fetch an address |
| `agent-mention-symbol`, `agent-mention-thread`, `agent-mention-rule` | | | The same list, at that tab |
| `agent-slash-command` | `/` first in the message box | Agent > Slash Command…; panel context menu | List the slash commands |
| `agent-restore-checkpoint` | | Agent > Restore Checkpoint; panel context menu on a message of yours | Put the files back as they were before that message (the last one from the Agent menu) |
| `agent-profile` | | Agent > Profile…; panel context menu | Choose the profile of Wye Agent for this run |
| `agent-rules-library` | | Agent > Rules Library…; panel context menu | List your rules to edit one, or name a new one |
| `agent-new-rule` | | Agent > New Rule… | Make a rule of the library and open it |
| `agent-toggle-default-rule` | | Agent > Default Rule On/Off | Make the rule in front a default rule, or not (save it to apply) |
| `agent-follow` | | Agent > Follow Agent On/Off; panel context menu; the sight icon under the message box | The editors go where the agent of the thread shown reads and writes, until you do something in them |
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

### Profiles

A profile is the set of tools Wye Agent is offered. Three are built in:

| Profile | Tools |
| --- | --- |
| Write (`write`) | All of them, and the MCP servers' tools: the default |
| Ask (`ask`) | `list_files`, `read_file`, `search`: it reads and answers, and changes nothing |
| Minimal (`minimal`) | None: a conversation with the model alone |

Agent > Profile… (`agent-profile`) chooses one for the run; `"ai": {"default_profile": ...}`
is the one a run starts with. `"ai": {"profiles": {...}}` adds profiles of your own, or replaces
a built-in one by its id: each offers the tools it sets to `true`, and the MCP servers' tools
with `"enable_all_context_servers": true`. A profile is applied to every thread of Wye Agent
from its next request; a tool it does not offer is refused if the model asks for it all the
same. Over the message box the panel names the profile, when it is not one that offers every
tool ("Profile: Ask"). The permission mode (ask, auto, plan) is apart from the profile and
applies too: plan mode offers only the tools that read, whatever the profile. External agents
have their own tools and modes: profiles are for Wye Agent.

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

### Your rules library

Rules of your own, for every project, are Markdown files in the `rules` folder of the
configuration folder (`~/.config/wye/rules/NAME.md`). Agent > Rules Library…
(`agent-rules-library`) lists them, the default ones marked: choose one to edit it, or type a
name that is not there to make it. Agent > New Rule… (`agent-new-rule`) makes one. A rule
starts with a header:

```markdown
---
title: Commit messages
default: true
---

Write commit subjects in the imperative, at most 72 characters.
```

A **default** rule goes to Wye Agent with every message, after the project's rules file, in the
same way; Agent > Default Rule On/Off (`agent-toggle-default-rule`) turns `default:` on or off
in the rule in front (save it to apply). Any rule can also go with one message: `@` and its
Rules tab, or `/rule`. The panel counts the default ones beside the project's rules file
("Rules: AGENTS.md + 2 of yours"). At most 64 KB of a rule and 128 KB of all the default ones
together are sent; a file whose name is not letters, digits, spaces, `-`, `_` and `.`, a link,
a folder or a file that is not UTF-8 text is passed over. The folder is read again at most once
a second. External agents do not get your rules.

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
        // The editors follow the agent from the start, and again with each message sent:
        // true or false. Default: false.
        "follow": false,
        // Milliseconds the lines an agent last read or wrote in a file stay tinted, with the
        // AGENT label at them, 0..60000; 0: no tint, only the bar in the gutter for what it
        // wrote, and the label only while it works there. Default: 2000.
        "change_highlight_ms": 2000,
        "permission_mode": "ask",    // "ask", "auto" or "plan"; default: "ask"
        "command_network": false,    // default: false
        "command_timeout": 600,      // seconds, 1..600; default: 600
        "allowed_commands": [],      // lists of words, such as "make test"; default: []
        "denied_commands": [],       // default: []
        // The profile a run starts with: "write" (every tool), "ask" (list_files,
        // read_file, search), "minimal" (none), or one of "profiles". Default: "write"
        "default_profile": "write",
        // Profiles of your own, or a built-in one replaced by its id: the tools set to true
        // are offered (list_files, read_file, search, edit_file, write_file, delete_file,
        // rename_file, run_command), and the MCP servers' tools with
        // "enable_all_context_servers": true (default: false). Default: {}
        "profiles": {
            "review": {
                "name": "Review",
                "tools": { "list_files": true, "read_file": true, "search": true },
                "enable_all_context_servers": false,
            },
        },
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
  against the real services. That covers files sent as themselves: the scripted model checks
  that a document's source is base64 of `application/pdf`, as the service asks, but whether a
  real model reads a given PDF, and how many of its pages, is not checked. Anthropic refuses a
  PDF of more than 100 pages, or a request of more than 32 MB; its error is shown as any other.
- A file sent as itself is read whole before it is looked at, however large. Its bytes are
  kept in the thread's conversation, which is saved with the thread, as pictures are. A Word,
  Excel or other document goes to Wye Agent only as a PDF: export it first. A local model
  takes no file but text. An external agent is given each file whole, as base64: what it does
  with a type it does not read is up to it. A text file goes as text whatever its extension.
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
- Only one rules file of the project is used, from the top of the folder: rules files in
  subfolders are not read. Your own rules (the rules library) go to Wye Agent only.
- Mentions: symbols are those of the files that are open, by their outline, not the whole
  project's; a page is fetched as it is served, without running its scripts, and an address
  that needs signing in gives that page. A fetch for `https://` needs `curl`, as the agent does.
- Profiles are chosen for the run, for every thread of Wye Agent at once, not per thread, and
  the panel does not keep the choice across restarts.
- Checkpoints are kept in memory for the run: they do not come back with a thread from an
  earlier run. They record what the agent changes through Wye (its tools, and the files an
  external agent asks Wye to write); a command the agent runs that writes files on disk
  (`run_command`), and changes you make yourself after a message, are not recorded, and a
  restore does not undo them. Checked with the scripted model, not a real one.
- The icons of on/off options are chosen by a word in the option's id or name (`follow`,
  `fast`, `ultracode`): an agent that names such an option otherwise shows it by name, and
  one that uses the word for something else gets the icon all the same. The name under the
  pointer was looked at in a picture; no test checks it.
- Following the agent: only the thread shown is followed; one that works behind it opens its
  files without bringing them to the front. One mark is kept per file, of the last place
  only, and the tint, the bar and the label are not drawn in the Agent Changes tab. A mark
  cannot tell the agent's text from what you typed inside it afterwards. A file that is not
  UTF-8 text is not gone to. What an agent reads is marked only while it is followed. An
  external agent is followed where Wye hears of it: the files it asks Wye to read or write,
  the `locations` of its tool calls, whose line is taken as counted from 1, and the files of
  their diffs. A file it reads or writes on disk by itself without saying so is not followed,
  a location outside the thread's folder is passed over, and so are the calls an agent tells
  again when it loads a session of an earlier run. Of an agent that writes on disk itself,
  the change is marked only in a file that has no unsaved changes, as one span from the first
  to the last line that differ, and only if Wye had the file before the write: a file it did
  not have is marked whole. Anything that changes on disk in that file while the agent
  answers is taken for the agent's. The read of a location has no length, so it is marked to
  the end of the file. Checked with the scripted model and the scripted agent, not with a
  real one; what Claude's adapter sends (`claude-agent-acp` 0.115.1) was read from its code,
  and the scripted agent sends the same. The tint, the bar and the label are drawing code:
  they are covered by the `agent.mark`, `agent.tint` and `agent.label` queries of the
  application tests and were looked at in a screenshot with the Metal renderer, not by unit
  tests or mutation testing.
- Times are those of the computer's clock, in its time zone, and are not changed when the
  clock or the zone is. Threads kept before Wye recorded times show none for what was said
  then. An external agent that loads a session tells the conversation again without times:
  each note it tells that is the same, at the same place, as the one kept takes its times, and
  the others have none. The marks are drawing code: they are covered by the `agent.times`
  query of the application tests and were looked at in a screenshot with the Metal renderer;
  the hover of a note under the pointer is not checked by a unit test. Copy Thread does not
  write the times.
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
