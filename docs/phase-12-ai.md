# Phase 12: AI

Completions shown as ghost text while typing, and a panel to talk to an agent that reads the
project and proposes changes to it. The model is Anthropic's, a local server's, or an external
agent program; nothing is written to a file until its changes have been looked at.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): an agent proposes a multi-file change and it
can be accepted hunk by hunk. **Met with a scripted model, not tried with a real one**:
`make smoke-agent` has the agent change three files through its tools, opens the review, accepts
one hunk, rejects another, accepts the rest, has a second round rejected whole, saves, and
compares the files on disk. The model in it is `tests/fake_model.c` on a loopback socket. No
request was made to the real service: `ANTHROPIC_API_KEY` was empty where this was built.

## Using it

Wye reads the key from its environment and from nowhere else. A key written in the settings is
ignored, and none is ever logged or shown. Start Wye through the 1Password CLI:

```
op run --env-file=.env.tpl -- build/release/wye .
```

with a `.env.tpl` that holds a reference, not the key:

```
ANTHROPIC_API_KEY=op://Company/Anthropic/api-key
```

Without a key the panel says so and nothing is sent.

| Keys (macOS) | Action |
| --- | --- |
| Cmd+Shift+A | Agent panel (also the spark in the status bar) |
| Enter, Shift+Enter | In its field: send, a new line |
| Ctrl+C | In its field: stop the agent's turn |
| Cmd+Enter | In its field: stop the turn and send the first queued message now |
| Cmd+C | In the panel: copy the selected text of the conversation (or of the field) |
| Escape | In its field: stop editing a message sent; otherwise back to the editor |
| Alt+Cmd+Y, Alt+Cmd+N | Accept, reject the proposed change at the cursor |
| Tab, Escape | Take, dismiss a completion shown as ghost text |

The panel shows the conversation as it streams in, each tool call as one line with a mark for
running, done or failed. The panel is laid out as Zed's. The menu at the top (the agent's name,
**Wye Agent** for the models of the settings) chooses who is asked: a model of the settings,
another one by name, or an external agent; choosing starts a new thread. **+** at its right
starts one too; while the agent works, a button with a red square beside it stops the turn.
Each thread's tab carries a ring of dots that turns while it works and a still yellow `?` while
an external agent waits for an answer; the end of the conversation repeats it ("Working",
"Waiting for your answer"), and the spark in the status bar pulses or turns yellow for any
thread when the panel is out of view. The loop wakes every 125 ms only while a thread works,
for the ring to turn. Add to Agent Thread, in the editor's
context menu, puts the selection (or the cursor's line) with its file and line numbers into the
next message. A whole file goes the same way: dropped on the panel from the Finder, dragged there
from the file tree (when the two are not tabs of the same dock), with Add to Agent Thread in the
file tree's context menu, or chosen from the project's files with the command
`agent-add-file`. Only text, and at most 64 KB a message: a picture is refused. A file of the
project that does not fit goes by path instead (its chip says so): the message names it and asks
the agent to read it with its tools. So does a file from outside the project with an external
agent; Wye Agent cannot read those, and refuses one that does not fit. While a
file is dragged over it the panel lights up. Each file or selection added shows as a chip over
the text of the message box, with its name; its cross takes it out again. Each thread has its own
message box: a draft and its chips stay with the thread they were written in.

The person's messages are drawn in frames, as in Zed: the editor's background, a thin border,
rounded corners, a margin inside, and a blank line more above each one; the agent's answers stay
on the panel's background. With Wye Agent a frame lights up under the pointer and shows **Edit**
on its top edge (also Edit Message in the context menu, `agent-edit-message`): the message goes
back into the field, its frame turns the accent color and what came after it is greyed. Enter
sends it in the old one's place, dropping everything after it from the transcript and from the
conversation the model reads; Escape (`agent-edit-cancel`) leaves the thread as it was.

The message box holds a row of controls under the text. At the right is the model in use; clicking
it lists the models of that agent only. When an external agent offers a choice of models (the
protocol's `configOptions` entry of category `model`, or the older `models` list), choosing one
sends `session/set_config_option` (or `session/set_model`) and the thread goes on. Its mode
(option of category `mode`) is just left of the model. Its other options sit at the left: the
on/off ones by name, lit when on and flipped with a click, the others as `Name: value` with a list.
The controls go onto more rows when the panel is narrow.

A line above the message box shows what the thread used: the input tokens (of which cached),
the output tokens, the speed of the answer in output tokens a second (live while it streams),
and for external agents the context used out of its size and the cost when the agent reports
them (`usage_update`). Anthropic and OpenAI-compatible servers report their tokens (Wye asks the
latter for `include_usage`). A `~` marks a guess: the speed is measured over the streamed text,
pauses over 1.5 s left out, and when no count is reported the tokens are estimated at four
characters each, which is what an external agent such as Claude Code gets.

What an agent edits becomes **proposed changes**: the files open as tabs with the new text,
unsaved. **Review Changes** opens one tab with every changed hunk of every file, old lines in
red, new in green, as in the project diff; the text in it can be edited. Accept moves the cursor
to the next change, so a review is a row of Alt+Cmd+Y and Alt+Cmd+N. Rejecting is one undo step
in the file. **Accept All** and **Reject All** do the rest. Accepted changes are still only in
the editor: save the files as usual.

A completion appears greyed after the cursor when typing pauses. Typing what it says keeps it,
anything else drops it. `"inline_completions": false` turns them off, and so does the action
"toggle-inline-completions" for the run.

Settings (`settings.json` in the configuration folder; all optional):

```json
{
  "ai": {
    "provider": "anthropic",
    "model": "claude-fable-5-2",
    "completion_model": "claude-haiku-5-5",
    "base_url": "https://api.anthropic.com",
    "api_key_env": "ANTHROPIC_API_KEY"
  },
  "inline_completions": true,
  "mcp_servers": { "docs": { "command": ["docs-mcp", "--stdio"], "env": { "TOKEN": "$DOCS_TOKEN" } } },
  "agents": { "other": { "command": ["other-agent", "--acp"] } }
}
```

Those are the defaults of `"ai"`. `"provider": "openai"` speaks the chat completions format to
a local server (default `http://localhost:11434/v1`, Ollama; no key needed, `"model"` required).
`"effort"` (low to max) and `"max_tokens"` are passed on. `"refusal_fallback": false` stops
Wye from asking Anthropic to answer with another model when the first declines; it is on by
default, for the agent only. An `env` value written `$NAME` is taken from Wye's own environment,
so a server's token can come through `op run` as well.

A thread that finishes, fails, or (an external agent) begins to wait for an answer while the
window is not the active one is announced as Zed does: the Dock icon bounces or the taskbar
entry lights up, and on macOS, run as `Wye.app`, the system shows a notification with the
thread's name. `"notify": false` in `"ai"` turns that off; `"notify_sound"` (`"never"`,
`"when_hidden"`, `"always"`) adds the system's alert sound.

**What leaves the machine.** Whatever the agent's tools read goes to the provider named in
`base_url`: file names, the files it opens, search results, and what is added to a message. A
completion sends the text around the cursor (up to 6 KB before, 1 KB after) and the file's
name. Files that the project's ignore rules leave out, where keys tend to live, are not read,
searched, listed or completed in. An external agent is a program of its own: what it reads and
where it sends it is up to it.

A message sent while the agent works is queued. The queued messages are listed over the field,
the first to go at the top; each goes when the turn before it has ended, one at a time. A row's
arrow sends that message now (the turn under way is stopped), its cross takes it out, a click on
it puts it back into the field. The panel's context menu has Send Next Queued Message Now, Edit
Last Queued Message, Remove Last Queued Message and Clear Queue. After a turn that was stopped
or ended in an error the queue is held: Enter in the empty field sends the next one. The user's
view of it is in [documentation/ai-agent.md](../documentation/ai-agent.md).

## Design

- **`src/ai/` is headless** (library `wye_ai`): it knows nothing of windows and runs whole in
  the tests. `src/app/agent.c` gives it the project and draws the panel.
- **HTTP is written here** (`src/net/http.c`, in `src/ai` until phase 15 moved it to `wye_net`
  so that `src/docker` could use it without the AI module): the request, the response parser
  (lengths, chunks, until-close, 1xx, trailers) and server-sent events, each bounded. `http://` goes over a plain
  socket on a thread of its own. **`https://` goes through the system's `curl`** run as a child
  that only does the TLS: `curl -q --http1.1 --raw -i -sS -N ... -K -`, the URL and headers
  given on its standard input and the body on another descriptor, so the key is never on a
  command line that `ps` shows; what it prints is the raw response and goes through the same
  parser. Writing TLS from scratch was not attempted; linking a TLS library was the alternative,
  and curl is already on every machine Wye builds on.
- **Providers** (`provider.c`): a conversation is kept in a neutral shape and written in the
  provider's own for each request. Thinking blocks and others Wye has no use for are kept as
  they came and sent back unchanged. Tool inputs stream in as text and are parsed strictly when
  complete; a call cut off by the token limit, or in a declined answer, does not run.
- **The agent loop** (`agent.c`) offers five tools (`tools.c`): list files, read a file, search
  (the project search of phase 7), edit by exact replacement, write a whole file. **No tool runs
  a command.** Every path is confined to the project: no `..`, nothing in `.git`, no link that
  leads outside (the deepest existing folder is resolved), no ignored file. Requests that fail
  for a passing reason are tried three times, waiting as `retry-after` says.
- **Drawing the conversation.** Every note is laid out from Markdown by `markdown_cells`
  (`src/text`): rows of monospace cells, each with runs that are bold, italic, code, struck or a
  link, and rows of code or of a picture. The panel draws the runs in the font's variants, code
  rows in the colors of their language (`markdown_code_styles`), the lines of a `diff` block by
  their first character, and a picture across as many rows as it is high. A tool call's line is
  followed by its `detail`: what an external agent's call produced and the files it changed.
- **What an external agent sends** becomes Markdown in `src/ai/acp.c`, headless and tested:
  `acp_block_markdown` for a block of a message (text, image, audio, a link to a resource, an
  embedded resource) and `acp_tool_markdown` for the `content` of a call (its output, cut after
  20 lines with any open fence closed; a diff with two lines of context, made by `diff_lines`).
  The bytes of an image are decoded, written once under `$TMPDIR/wye-agent-images` with the
  first 24 hexadecimal digits of their SHA-256 as name, and shown from there, since pictures are
  drawn from files. Link destinations go between angle brackets; one holding `<`, `>` or a line
  break is not linked.
- **Copying** works on places in the transcript (`TranscriptPoint`: a note and a byte offset in
  what its rows show), because the rows are wrapped again whenever the panel changes width or an
  answer streams in. Each row remembers its note and offset, so a click is turned into a place by
  measuring the row's text, and the selection survives the rewrapping. A selection is copied from
  the rows (wrapped lines joined again, without the Markdown marks); Copy Message and Copy Thread
  use the transcript's own text, by `transcript_text` and `transcript_markdown` in `src/ai`,
  headless and tested.
- **The queue** (`MessageQueue` in `agent.h`) is one type for both kinds of agent, owned by the
  thread (`ai_agent_queue`, `acp_queue`), so the threads not shown drain theirs as they are
  polled. `ai_agent_send` and `acp_prompt` always push; the first message is taken when the
  agent is idle, and again at the end of `ai_agent_poll` or when the answer to
  `session/prompt` arrives. A queued message is not in the conversation or the transcript
  until then, so removing or editing one never touches what the model has read. A turn that
  said an error, or was stopped, sets `held` instead of taking the next; sending or
  `ai_agent_resume` / `acp_resume` clears it. Send now moves the message to the front and
  stops the turn: at once for the built-in agent, and for an external one by `session/cancel`,
  the message going when the prompt's answer comes back. The state of an external agent does
  not pass through ready between two queued messages, so the notification of a finished turn
  is said once, at the end of the queue.
- **MCP** (`mcp.c`): servers over stdio, `initialize`, `tools/list`, `tools/call`. They are
  programs the person names in their own settings file; Wye has no per-project settings, so a
  repository cannot add one. Their tools are offered as `server__tool`.
- **External agents** (`acp.c`) speak the Agent Client Protocol: a session, prompts, updates,
  permission questions (shown as a question with the agent's own options), and reading and
  writing files through Wye, with the same confinement, so that their writes are proposals too.
- **Proposed changes** (`src/app/agent.c`): an edit goes into the file's buffer, and for each
  file the text from before is kept as its baseline. The hunks to review are the difference
  between the two, computed with phase 9's `git_hunks`; the review tab is a multibuffer filled
  by `git_add_changes`, the loop of the project diff made into a function both use. Accepting
  a hunk moves its lines into the baseline (`git_stage_hunk`); rejecting replaces them with the
  baseline's. A file that equals its baseline is done with.
- **Completions**: the request is made on the HTTP thread from a copy of the text; the answer is
  cut to one line and shown through the display map's inlay layer, which language-server hints
  use too (they come back when the ghost text goes). Tab and Escape are bound in a key context
  of their own, "ghost", looked at before the editor's.

## Verification

- `tests/test_ai.c` (33 tests, part of `make test`): URLs; the response parser on eight shapes
  of response cut at every byte position and in every piece size, and on nineteen malformed
  ones; the limits on head, body, chunk line and trailers; server-sent events at every piece
  size; request text and curl configuration, with header values that try to add a line; the
  client against the fake over a socket and through curl (chunked, close, slow, cut short, 3 MB,
  70 kB posted), cancelling and stalling; both providers' request bodies and streams; the agent
  loop (three files edited after a thinking block that must come back unchanged, bad paths,
  broken tool input, a cut-off answer, a refusal, 400, 401 without the key in the message, 529
  retried, stop in mid-answer, a local model with a tool); path confinement, including a link
  out of the project; the tools; an MCP server (pages, odd names, environment, an error, a
  crash in mid-call); a fake external agent (read, permission granted and refused, write as a
  proposal, writes outside refused, cancel); the queue by itself (order, copies of images,
  the limit of 32), and with both kinds of agent: messages sent one after another as turns
  end, held after a 400 and after a stop, resumed, a new message going behind the held ones,
  removing and clearing, and send now giving up a turn that hangs; a message sent again in
  place of an earlier one (`ai_agent_resend`: the transcript and the conversation cut there,
  a turn that hangs given up, the queue kept behind it, the first message replaced); the text
  copied from a
  transcript (across notes, in either order, past the end, never inside a character) and the
  thread as Markdown.
- `fuzz/fuzz_http.c`: a response parsed whole, in pieces and a byte at a time gives the same
  status and body within the limit; chunked bodies come back as sent; events are the same
  however the stream is cut; any event through both providers' parsers leaves an answer that
  can be sent back as well-formed JSON; MCP lines, tool lists and results. It found one bug: a
  body's count went past its limit before the failure was reported.
- `make smoke-agent`: the scenario above in the hidden app, plus a completion taken with Tab,
  one typed over and one dismissed; four files compared with what is expected. The first
  request is written while a slow answer comes in, so it reaches the model only through the
  queue, and is left as a draft while another thread's field is emptied, so it is sent only if
  each thread keeps its own; the second is queued behind a turn that never ends and sent now with Cmd+Enter, and
  a third is taken out with `agent-queue-remove`. Copying: a drag over three notes is shown
  selected (`selection.bmp`); the first message, selected with a triple click and copied with
  Cmd+C, and the thread copied with Copy Thread, are pasted into a file that is then compared.
  Editing: the pointer over a message shows its Edit button (`hover.bmp`), the last message is
  edited (`editing.bmp`) and sent again as another one, and the thread copied afterwards has
  the new message and its answer and not the old one.

## Limits

- Not tried with the real Anthropic service, with a real local model, a real MCP server or a
  real external agent: only with the scripted fakes in `tests/`. The wire formats follow the
  published ones as of this writing.
- Notifications: the rule for when one is due (`ai_watch_step`) and the two settings are
  tested; that the Dock icon bounces, that macOS shows the notification and that the sound
  plays was not shown by a machine and needs a person, with `Wye.app` in the background. A
  system notification needs the application bundle, and macOS may refuse one that is not
  signed. On Linux there is no notification and no sound, only the window's request for
  attention.
- The queue: a message cannot be put into the turn under way (no steering), and the queue is
  not kept between runs. Clicking the rows of the list (arrow, cross, edit) was not shown by a
  machine: the smoke test reaches the same code through the key and the actions. With an
  external agent that never answers `session/cancel`, send now waits for ever, as Stop does.
- `curl` has to be installed for `https://`. Looking up a host name for a plain `http://`
  address can stall its thread for as long as the resolver takes; stopping does not wait for it
  but the thread stays until then.
- A completion is one line, shown only for files of the project, and asked for again only after
  more typing. There is no edit prediction (see [EDIT_PREDICTIONS.md](EDIT_PREDICTIONS.md)).
- The baseline cannot tell an agent's edits from the person's own made afterwards in the same
  file: both show as proposed changes until accepted. Changes are kept for the run only; after a
  restart the unsaved text is gone like any other.
- A new file all of whose changes were rejected stays open as an empty unsaved tab. The folders
  of a new file are made when its change is accepted, not when it is saved.
- An agent cannot delete or rename a file, and cannot run anything.
- The conversation is not kept between runs, and is sent whole with every request: a long
  thread ends when the model's context is full. Over the conversation the pointer stays an
  arrow: there is no text cursor shape yet. Copy Message by right-click and Shift-click were
  not shown by a machine, only through the same code as the actions.
- A tool call of an MCP server that never answers holds the turn until Stop.
- Editing a message sent: only with Wye Agent, since ACP has no way to take a turn back; not
  for a message with images. Changes proposed in the turns dropped stay to review: they are not
  undone. Tokens already spent stay counted. Clicking Edit was not shown by a machine (the smoke
  test uses the action, which the button calls); its look was checked on the Metal renderer
  only. The edited text goes into the field below, not into the frame itself as in Zed.
- The model chosen in the panel lasts for the run; the settings file is not written.
- Markdown in the panel: a picture at a web address is not fetched, and a `data:` address is not
  drawn; only images sent as blocks by an external agent are. The pictures written to
  `$TMPDIR/wye-agent-images` are not removed by Wye. A terminal in a tool call is not shown, as
  Wye lends none. The pointer does not change over a link. The drawing was checked on the Metal
  renderer, with the scripted model, by a screenshot; not with a real external agent.
- The token speed of an external agent is always estimated, and its output count too unless
  it reports usage; Claude Code's adapter reports context and cost through `usage_update` only
  in recent versions.
