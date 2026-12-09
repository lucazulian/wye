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
  agent's turn.
- The conversation streams in. Each tool call is one line, marked as running, done or failed.
- The menu at the top, with the agent's name (**Wye Agent** for the model of the settings),
  chooses who is asked: the model of the settings, the completion model, or an external agent.
  Choosing starts a new thread. **+** next to it starts a new thread too, and becomes **Stop**
  while the agent works.
- Under the field, at the right, is the model in use. Clicking it lists the models of that agent.
  An external agent that offers modes or other options shows them in the same row.
- A line above the field shows what the thread used: input tokens (and how many were cached),
  output tokens, and the speed in tokens a second. For external agents it can also show the
  context used and the cost, when the agent reports them. A `~` marks an estimate.

### Threads

Up to 8 threads can be open at once, shown as tabs in the panel. A thread that is not shown goes
on working in the background. Right-click in the panel for New Thread, Next Thread, Rename
Thread…, Close Thread, Stop, Choose Model or Agent…, Review Changes, Accept All Changes, Reject
All Changes, and Inline Completions On/Off.

A conversation is kept for the run only. It is sent whole with every request, so a very long
thread ends when the model's context is full.

### Adding context to a message

What you add shows as a chip above the text of the message, with a cross to take it out again.

- **A selection**: Add to Agent Thread in the editor's context menu (`agent-add-selection`). It
  adds the selection, or the cursor's line, with its file name and line numbers.
- **A file**: drop it on the panel from the Finder, drag it from the file tree, choose Add to
  Agent Thread in the file tree's context menu (`agent-add-tree-file`), or run `agent-add-file`
  from the command palette to pick one of the project's files.
- **Images** (PNG, JPEG, GIF, WebP): added the same way as files, at most 8 per message and
  5 MB each. Only the Anthropic provider and external agents that accept images can take them;
  local models cannot.
- **Review comments**: Git > Send Review Comments to Agent (`review-send-comments`) adds the
  comments of the current review to the next message. See [review.md](review.md).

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

### Actions, keys and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `agent-panel` | Cmd+Shift+A | View > Agent Panel | Show or hide the agent panel |
| `agent-send` | Enter (in the field) | | Send the message |
| `newline` | Shift+Enter (in the field) | | A new line in the message |
| `agent-stop` | Ctrl+C (in the field) | Panel context menu: Stop | Stop the agent's turn |
| `agent-new-thread` | | Panel context menu: New Thread | Start a new thread |
| `agent-next-thread` | | Panel context menu: Next Thread | Show the next thread |
| `agent-rename-thread` | | Panel context menu: Rename Thread… | Rename the thread shown |
| `agent-close-thread` | | Panel context menu: Close Thread | Close the thread shown |
| `agent-choose-model` | | Panel context menu: Choose Model or Agent… | Choose the model or the external agent |
| `agent-add-selection` | | Editor context menu: Add to Agent Thread | Add the selection to the next message |
| `agent-add-tree-file` | | File tree context menu: Add to Agent Thread | Add the file to the next message |
| `agent-add-file` | | | Pick a project file to add to the next message |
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

The built-in agent (Wye Agent) has five tools:

| Tool | What it does |
| --- | --- |
| `list_files` | List the project's files, or those under a folder |
| `read_file` | Read a file as it is in the editor (unsaved changes included), or a range of lines |
| `search` | Search every file of the project; text or regular expression, optional globs |
| `edit_file` | Replace an exact piece of text in a file: a proposed change |
| `write_file` | Propose the whole text of a file, new or existing |

None of these asks for approval, because none of them changes anything on disk or runs a
program: reading is confined to the project, and writing only makes proposed changes for you to
review. **No tool runs a command.**

Every path is confined to the project folder: no `..`, nothing inside `.git`, no symbolic link
that leads outside, and no file that the project's ignore rules leave out. The agent cannot
delete or rename files.

A request that fails for a passing reason is retried up to three times. One message may lead to
at most 60 requests.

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
- Other agents are listed in `agents` in your settings. At most 8 agents in all.
- When an external agent asks permission before doing something, Wye shows the question with the
  agent's own options.
- What an external agent reads and where it sends it is up to that program, not Wye.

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
    // At most 8, counting "Claude Agent", which is always there unless an entry here
    // has that name.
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
  results) and what you add to a message. For completions, the file's name and the text around
  the cursor.
- Files that the project's ignore rules leave out, where keys and passwords tend to live, are
  not listed, read, searched or completed in by Wye.
- MCP servers and external agents are programs of their own: what they read and where they send
  it is up to them.

## Limits

- Tried only against scripted stand-ins of the model, MCP servers and external agents, not
  against the real services.
- `curl` must be installed for `https://` addresses.
- A completion is one line, only in files of the project.
- The review cannot tell the agent's edits from your own made afterwards in the same file: both
  show as proposed changes until accepted. Proposed changes are kept for the run only.
- A new file whose changes were all rejected stays open as an empty unsaved tab. The folders of
  a new file are made when its change is accepted.
- The agent cannot delete or rename files, and cannot run anything.
- The conversation cannot be selected or copied, and is not kept between runs.
- An MCP tool call that never answers holds the turn until Stop.
- The token speed of an external agent is always an estimate.
