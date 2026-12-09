# Edit predictions

How to bring Zed's edit prediction to Wye: what Zed does, what Wye has and lacks, which model to
run, and the [prompt](#implementation-prompt) to hand to a coding agent to build it. This is the
"inline completion" item of phase 12 in [PROMPT.md](PROMPT.md). It does not depend on phases 7
to 11. It is implemented: [phase-12a-edit-predictions.md](phase-12a-edit-predictions.md) says
what was built, how it differs from this note and what is still unverified.

Sources were read, and speeds measured, on 2026-12-08.

## Summary

- An edit prediction is not a completion. The model sees the **recent edits** and **rewrites a
  small window** around the cursor; the editor diffs the result against the text. That is how it
  can fix the next line after a rename, or delete something.
- **The model is a setting, and the default is Zeta 2.1**, the one Zed uses: 8B parameters, a
  5.1 GB download. On the M1 Pro used for development expect 2 to 5 s per prediction (an
  estimate), which is slow for typing.
- **Smallest model worth using: Sweep Next-Edit 1.5B** (1.5 GB), one setting away. It takes about
  0.5 s on the same machine. The 0.5B of the same family is too often wrong.
- **Everything can be automatic.** With `"enabled": true`, Wye can download `llama-server` and the
  model, check them, start the server on a private socket and connect. See
  [Automatic setup](#automatic-setup).
- **The status bar shows** the model, its state, tokens in and out, and speed.
- N-gram speculative decoding and a prompt laid out for the cache are required: without the first,
  the 1.5B goes from 0.5 to 2.4 s.
- Most of the work in Wye is the edit history, drawing changes that span lines, and dropping bad
  or late answers. The network part is small.

## What Zed does

| Topic | Behaviour |
| --- | --- |
| Request | Sent as you type; a new edit makes the old request obsolete |
| Providers | Zeta (default, hosted), Copilot, Mercury, Codestral, Ollama, any server with `/v1/completions`, none |
| `eager` mode | The prediction is shown inline, unless the completion menu is open |
| `subtle` mode | Shown only while a modifier (`alt`) is held |
| Accept | `alt-tab` always; `tab` too in eager mode, except when the completion menu is open |
| Accept a part | Next word `ctrl-cmd-right`, next line `ctrl-cmd-down` |
| Ask by hand | `editor: show edit prediction`; skips the debounce, and works where predictions are hidden |
| Turn off | Globally, per language, per path (`disabled_globs`) |
| Debounce | 0 ms for Zeta, Ollama and compatible servers; 75 ms Copilot; 150 ms Codestral |
| Context | Edit history, text around the cursor, definitions of nearby symbols from the language server |
| Training data | Collected only with opt-in, only in open source repositories |

Zeta 2 rewrote the whole window. Zeta 2.1 splits it with numbered markers and writes only the
part that changes: from about 270 to 90 output tokens on average, and from 189 to 136 ms at the
median on Zed's servers. Output length is what costs, and more so on a laptop.

**What not to copy:** data collection, accounts, and the long list of providers. One protocol
(`/v1/completions`) and two prompt formats cover every local model worth running.

## What Wye has and lacks

| Need | Today | To do |
| --- | --- | --- |
| Text to send | `BufferSnapshot`, immutable and cheap | Nothing |
| Place for the answer | `Anchor` | Nothing |
| Recent edits | `buf_text_edits` logs positions and lengths, not the removed text | A history module: keep a snapshot per burst of typing and diff it |
| Diff of the answer | `diff_lines`, not used by the app yet | A second pass inside changed lines |
| Connection | `Channel` takes any socket | A small HTTP/1.1 client with streaming |
| JSON | `base/json` | Nothing |
| Server process | `process_start`, crash back-off in the LSP client | Start, share and stop `llama-server` |
| Downloads | `language/install.c`: curl, SHA-256, unpacking, progress | Share that code; add pinned files, and resuming for the model |
| Status bar | One string on the left, the frame meter on the right | A segment of its own, next to the meter |
| Ghost text on a line | `dmap_set_inlays` | It **replaces the whole set**, so inlay hints and predictions would erase each other: one set per owner |
| Ghost text over lines | Inlays cannot hold a newline | Draw it in a box first; virtual rows in the display map later |
| Keys | Contexts in `k_default_keymap`, first match wins | A `prediction` context, after `completion` |
| Undo, collaboration | Transactions and operations | Nothing: an accepted prediction is an ordinary local edit, and one that is only shown never enters the buffer |
| Definitions nearby | `lsp_request_at` | Later, fetched in the background |

## The model

### Measurements

MacBook with M1 Pro (16 GPU cores, 32 GB), macOS, the `llama-server` bundled with Ollama 0.40.21
(build 1.1.0-dev), all layers on the GPU, temperature 0. The machine was busy (load average 12 to
18), so an idle one should do better. Prompt: 160 lines of `src/editor/editor.c`, then a 20-line
window to rewrite; about 2,000 tokens in, 170 to 256 out.

| Model | Speculation | First request | After one more key | Memory (RSS) |
| --- | --- | --- | --- | --- |
| Sweep 0.5B Q8 | n-gram | 0.7-0.9 s | 0.2-0.4 s | 0.9 GB |
| **Sweep 1.5B Q8** | **n-gram** | **1.8-2.4 s** | **0.5-0.7 s** | **1.9 GB** |
| Sweep 1.5B Q8 | none | 4.0-5.4 s | 2.3-3.7 s | |
| 8B Q4 | n-gram | 13-15 s | 3-7 s | about 5.7 GB |
| 8B Q4 | none (through Ollama) | 18-19 s | 10 s | 5.7 GB |

The 8B rows use `qwen3:8b`, a general model, only to time that size; output was cut at 256 tokens
(200 through Ollama). Zeta 2.1 writes about 90, so expect roughly 2 to 5 s from it on this
machine. That is an estimate: Zeta itself was not run.

Here the models mostly copied the window, the best case for speculation. Quality was looked at
with six small C cases, where real changes were made; the 1.5B took 0.3 to 0.9 s on them:

| Case | 1.5B | 0.5B |
| --- | --- | --- |
| Field added to a struct: update its uses | right | half, and adds an `#include` |
| Variable renamed: rename its uses | right | right, but reformats the loop |
| Value added to an enum: add the `case` | right | wrong: writes a `main` instead |
| Parameter added: use it, update the call | right | half, and adds declarations |
| Empty function: write the body | right, with a redundant test | wrong |
| Nothing to do: change nothing | right | right |

Six cases are a sanity check, not a benchmark. Step 8 of the prompt builds a real one.

### What follows from the numbers

1. **N-gram speculation is required.** The answer is mostly a copy of text in the prompt, so the
   server can guess it. It makes writing the answer about 5 to 7 times faster.
2. **The start of the prompt must not move.** Reading 2,000 tokens takes 1.4 to 1.9 s; reading
   the 80 to 140 that changed takes 0.1. The file excerpt comes first, is cut at fixed line
   multiples, and stays *frozen* during a burst of typing. Only the blocks at the end are fresh.
   The measurements above assume this.
3. **Warm up after a jump.** When the cursor lands elsewhere, send the prompt with one output
   token, so that the first key does not pay for the whole read.
4. **A large model needs a shorter prompt.** An 8B took about 4 s to read 900 tokens and 9 s to
   read 2,000, so the budget depends on the model: 1,000 tokens for Zeta, 2,000 for Sweep 1.5B.
5. **Prefill the lines above the cursor** when the last edit was on the cursor's line: they are
   put in the prompt as already written. This halves the output, but gains little once
   speculation is on (0.4-0.6 s against 0.5-0.7 s), and hides fixes above the cursor. Optional.

### Choosing the model

`"model"` names an entry of a table built into Wye. An entry holds the prompt format, the token
budget and the debounce, so changing model is one setting, or a choice in the status bar's menu.

| `model` | Download | Memory in use | Format | On an M1 Pro | For |
| --- | --- | --- | --- | --- | --- |
| **`zeta-2.1`** (default) | 5.1 GB, Q4_K_M | about 6 GB | `zeta2_1` | 2-5 s, estimated | Max and Ultra chips, 32 GB |
| `sweep-1.5b` | 1.5 GB, Q8 | 1.9 GB | `sweep` | 0.5-0.7 s, measured | Every other Mac |
| `custom` | none | | from the settings | | Your own file or server |

The default follows Zed and favours quality. Its risk is that a first-time user on a small machine
sees predictions arrive too late and concludes that they do not work. So Wye keeps the default
but measures: if after 20 predictions the median is over 1.5 s, it offers `sweep-1.5b`, once.
With less than 16 GB of memory it offers it before downloading Zeta. It never switches by itself.

General chat models are a bad fit at any size: `qwen3:8b` copied the code unchanged, then wrote
an essay about it. Fill-in-the-middle models (`qwen2.5-coder:1.5b-base`) only insert at the
cursor: they complete, they do not edit.

### Running it by hand

To try a model before the feature exists, or for the `custom` entry:

```sh
brew install llama.cpp
llama-server --hf-repo sweepai/sweep-next-edit-1.5B \
    --hf-file sweep-next-edit-1.5b.q8_0.v2.gguf \
    -c 8192 -np 1 -ngl 99 --spec-type ngram-simple \
    --host 127.0.0.1 --port 8012
```

The first start downloads 1.5 GB. Instead of installing llama.cpp, the copy inside Ollama works:
`/Applications/Ollama.app/Contents/Resources/llama-server`. The measurements used that one, with
the model given by path (`-m`). The speculation flags were renamed in recent versions: check
`llama-server --help`.

Ollama's own server also runs the model, but with its default settings it did not speculate: 2.4
to 3 s per prediction. MLX is an alternative; it was not tried.

Sweep's blog no longer resolves, so keep a copy of the model file. Its SHA-256 is
`1321ea5e5d7529e60f9770c6a0b3a965f89542d16cf4ae51bab267f6a88150da`.

## Automatic setup

**Yes, it can all be automatic**, and Wye has most of the parts: `install.c` already downloads
language servers and checks them, and the LSP client already restarts processes that crash.

With `"enabled": true` in the settings:

1. Look for the server and the model in Wye's data folder (`~/.local/share/wye`).
2. Download what is missing, in the background, with the progress in the status bar.
3. Check each SHA-256. A file that does not match is deleted and never opened.
4. Start `llama-server`, or join the one another Wye window has started.
5. Wait for `/health`, send a warm-up, and begin predicting.

The editor is usable all along, and nothing is asked: turning the setting on is the consent.
Only the user's own settings file counts, so opening a project can never start a download. The
`prediction-toggle` command is easier to run by accident: it states the size and asks first.

### What is downloaded

| File | From | Size | SHA-256 |
| --- | --- | --- | --- |
| `llama-b12977-bin-macos-arm64.tar.gz` | GitHub, ggml-org/llama.cpp | 17 MB | `3eca6041c3a4e1a42c56136c34b88c55f5dc52028b8947f3e688548de1d7b1c9` |
| `llama-b12977-bin-macos-x64.tar.gz` | same | 13 MB | `3c8fd1a9910907f13bb47481499222bad2ad47d23772347cb1c16663ace83a0f` |
| `llama-b12977-bin-ubuntu-vulkan-x64.tar.gz` | same | 37 MB | `0c594d3959fc30b3bec61f7a6a488552bc78d97f3793ebd9e96400a4c168381a` |
| `llama-b12977-bin-ubuntu-vulkan-arm64.tar.gz` | same | 29 MB | `de471cf4f19b56cf41e08ea224ab821977a5d04073e493719e1b37fea0148611` |
| `zeta-2.1.Q4_K_M.gguf` | Hugging Face, mradermacher/zeta-2.1-GGUF at `8c2528af755e2a640232eb25e7991cd812e04b07` | 5,071,410,080 bytes | `f031e71d3a467f23457964f7168b9158189a91231efc28cc8b91e6ea473dd71b` |
| `sweep-next-edit-1.5b.q8_0.v2.gguf` | Hugging Face, sweepai/sweep-next-edit-1.5B at `409016591c6c1a94f545f22328a85a3516118f34` | 1,537,269,856 bytes | `1321ea5e5d7529e60f9770c6a0b3a965f89542d16cf4ae51bab267f6a88150da` |

- **The server's version is pinned in Wye's source**, not looked up as for language servers. The
  existing lookup would find nothing: llama.cpp's builds (`b12977`) are all marked pre-release,
  and its final releases (`v1.1.1`) hold only a `nightly-tag.txt` naming a build. There are also
  about 15 builds a day, and options get renamed. `b12977` is the build `v1.1.1` names.
- **Zed publishes no GGUF of Zeta.** The file is a conversion by a third party. The hash makes
  sure everyone gets the same file, not that the conversion is right: before shipping, check that
  Zed's `sample.prompt` gives its `sample.output`.
- **5 GB needs care**: resume after an interruption, no fixed time limit, and free space checked
  first (the file plus 2 GB). The development Mac has 4 GB free today: it could not download Zeta.

### How the server runs

```
llama-server -m <model> -c 8192 -np 1 -ngl 99 --spec-type ngram-simple
    --host <data>/run/<model>.sock --no-ui --no-slots --offline
    --cache-ram 512 --sleep-idle-seconds 600
```

- **A Unix socket, not a port.** By default `llama-server` accepts requests from any web page
  (CORS `*`), and what it holds is your code. A socket in a folder only the user can enter is out
  of a browser's reach, and needs neither a free port nor a key.
- **One server for all windows**: two copies of Zeta would take 12 GB.
- **Memory comes back.** After 10 minutes without requests the server unloads the model; the next
  request loads it again, which takes seconds.
- Its `--tools` and `--agent` options, which let a model run commands, are never passed.

Checked with the `llama-server` inside Ollama and a small model: the socket answers, no TCP port
is open, `/slots` and the chat page are off, and the memory is released when idle. **Not checked:**
starting the downloaded macOS build (files fetched by `curl` are not quarantined, so macOS should
allow it), and Zeta itself.

## Status bar

A segment on the right, beside the frame meter:

| State | Text |
| --- | --- |
| Downloading | `zeta-2.1: downloading 42% of 5.1 GB` |
| Loading the model | `zeta-2.1: starting` |
| Ready, nothing asked yet | `zeta-2.1: ready` |
| After a prediction | `zeta-2.1  in 980 (78 new)  out 90  45 tok/s  2.4 s` |
| Waiting for an answer | The last numbers, dimmed |
| Unloaded after 10 minutes | `zeta-2.1: asleep` |
| Failed | `zeta-2.1: not enough disk space`, in the theme's `bad` color |
| Off | Nothing |

- **in** is the whole prompt; **new** is the part that was not in the cache. A large number there
  explains a slow answer.
- **out** is what the model wrote, and **tok/s** the speed of writing it, speculation included.
- The last number is the time from the request to the full answer: the one that matters.

The numbers come from the `timings` object `llama-server` puts in the last event of the stream
(`cache_n`, `prompt_n`, `predicted_n`, `predicted_per_second`); another server gives at most
`usage`, and then Wye times the answer itself. A cancelled request sends no totals and leaves the
numbers as they were. In a narrow window the segment shrinks to `zeta-2.1  2.4 s`, then goes.

A click opens a menu: choose the model, pause, restart the server, show statistics (totals for the
session, median times, share of predictions accepted), delete downloaded models.

## Prompt formats

Two formats; the model decides which. File text goes in as it is: a file that itself
contains one of the format's special tokens gets no prediction.

### `sweep` (Sweep 1.5B)

```
<|file_sep|>src/editor/editor.c
{frozen excerpt of the file}
<|file_sep|>src/editor/editor.h.diff
original:
{lines before an edit}
updated:
{lines after it}
<|file_sep|>original/src/editor/editor.c
{the window before the last edit}
<|file_sep|>current/src/editor/editor.c
{the window now}
<|file_sep|>updated/src/editor/editor.c
```

The model continues with the new window. One `.diff` block per recent edit, oldest first. Stop at
`<|file_sep|>` and `<|endoftext|>`. No cursor marker. An answer equal to `current` means "no
change". Sweep v2 7B uses a different format (line ranges and a `<|cursor|>` marker).

### `zeta2_1` (Zeta 2.1, the default)

```
<[fim-suffix]>
{code after the window}
<[fim-prefix]><filename>related/file.c
{excerpt}

<filename>edit_history
--- a/src/editor/editor.c
+++ b/src/editor/editor.c
@@ -10,3 +10,3 @@
-old
+new

<filename>src/editor/editor.c
{code before the window}
<|marker_1|>{first part}<|user_cursor|>{rest of it}<|marker_2|>{second part}<|marker_3|>
<[fim-middle]>
```

The answer is `<|marker_i|>new text<|marker_j|>` and replaces what lies between those two markers;
remove `<|user_cursor|>` from it, and put the cursor there after accepting. Check the exact
newlines against `sample.prompt` and `sample.output` in the model's repository, and how it says
"no change" against Zed's source: the model card does not tell.

## Implementation prompt

Everything below is meant to be given to a coding agent as it is.

---

Add edit predictions to Wye, a code editor in C11. Read first: the ground rules of
`docs/PROMPT.md`, the sections above in this file, `docs/phase-6-lsp.md`, and the headers
`src/text/buffer.h`, `src/text/diff.h`, `src/display/display_map.h`, `src/platform/channel.h` and
`src/app/app.h`. `src/language/lsp.c` and `src/app/assist.c` are the model to follow for a
headless client polled by the main thread, and for its front end.

**Goal.** While the user types, Wye asks a local model for the next edit, shows it without moving
the cursor, and applies it with Tab as one undo step. Turning on one setting is enough: Wye
downloads the server and the model, starts them and connects. The status bar shows tokens and
speed.

**Rules**

- No new dependency. The HTTP client is written by hand on top of `Channel`.
- The main thread never blocks, and the frame stays under 8 ms. Opening, cancelling and closing a
  connection do not wait.
- `src/predict/` is headless and never links graphics. Requests work on snapshots; positions kept
  across edits are anchors.
- A prediction enters the buffer only when accepted, as an ordinary local transaction.
- Off by default. Wye's own server listens on a Unix socket. A `custom` server may only be
  `http://` on a loopback address; anything else is a settings error shown to the user. The model's output is untrusted text: never run, always validated.
- Every command is a named action, in the palette and in the menus (`src/app/menus.c`).

**Settings**

```json
"edit_predictions": {
    "enabled": false,
    "mode": "eager",
    "model": "zeta-2.1",
    "download": true,
    "server_path": "",
    "disabled_languages": [],
    "disabled_globs": ["**/.env*", "**/*.pem", "**/*.key"]
}
```

With `"model": "custom"`, a `"custom"` object gives `prompt_format`, `max_prompt_tokens`,
`debounce_ms`, and either `model_path` (a GGUF file that Wye serves) or `api_url` (a server that is
already running) with the `model` name to send. With `"download": false` only files already there
are used. `server_path` replaces the downloaded `llama-server`.

Work in this order. Each step builds, passes `make test` and leaves the editor usable.

1. **HTTP client** (`src/platform/http.{c,h}`). Over TCP or a Unix socket. GET and POST, one
   request per connection, HTTP/1.1,
   `Connection: close`. Parse the status, the headers, and bodies that are chunked, sized or ended
   by the close; then `text/event-stream` lines. Bound every size. Cancelling closes the socket,
   which makes the server stop working. Feed the parser one byte at a time in the tests, and add a
   fuzz target.

2. **Edit history** (`src/predict/history.{c,h}`). Per project, the last 8 bursts of *local* edits
   over all open files. A burst starts with a snapshot and ends after 1 s without typing, when the
   cursor moves more than 8 lines away, when the file changes, or when a remote operation arrives.
   Store its path and its old and new lines with 2 lines of context, at most 2 KB. Drop bursts
   that cancel out. Reloads from disk, formatting and remote edits are not history.

3. **Prompt and answer** (`src/predict/prompt.{c,h}`), as pure functions.
   - The window is 10 lines above and 10 below the cursor, at most 2 KB; no prediction when the
     cursor's line alone is longer.
   - The excerpt is at most 160 lines, starting at a multiple of 40, from a frozen snapshot.
     It is taken again only when the window leaves it, or after 2 s without typing if the text
     changed; both are followed by a warm-up request (step 4).
   - Keep to the model's budget (1,000 tokens for Zeta, 2,000 for Sweep), counted as bytes / 3. Drop the oldest edits first, then shrink the
     excerpt.
   - Build and parse both formats above. Test them byte for byte against stored files.
   - Turn the answer into `Replacement`s: `diff_lines` on the window, then trim the common prefix
     and suffix of each hunk at grapheme boundaries.
   - Reject an answer that is cut short (`finish_reason` is `length`), is not valid UTF-8, contains
     a special token, changes nothing or only trailing blanks, undoes the last burst, or adds more
     than 20 lines.

4. **Engine** (`src/predict/predict.{c,h}`), polled once per loop like `lsp_poll`.
   - Ask after a local edit, once the debounce has passed (Zeta 150 ms, Sweep 75 ms). One request at a time: a new edit
     cancels the one in flight.
   - When the excerpt was taken again, and once the cursor has rested for 300 ms, send a warm-up
     request with `max_tokens` 1 and ignore the answer. Zeta may need seconds to read a new
     prompt: check that a request cancelled meanwhile leaves what was read in the cache. If it does
     not, let warm-ups finish, or someone who keeps typing never gets a prediction.
   - Send `temperature` 0, `stream` true, `max_tokens` 512, the format's stop strings, and `cache_prompt` true.
   - Accept an answer only if the buffer is the one it was asked for, or if what was typed since
     is the beginning of the predicted text. That second case also applies to a prediction on
     screen: typing along with it shortens it and asks nothing.
   - Give up on a request after 30 s. When the server is unreachable, say so once in the status
     bar and retry after 1, 2, 4... up to 60 s.
   - Do not ask with several cursors, a selection, an input method composing, a file over 10 MB, a
     disabled language or path, or a field other than the editor focused.
   - Log time to first byte, total time and outcome (shown, accepted, dismissed, rejected and why)
     for the last 100 requests, in memory. An action shows the summary. Never write code to a log.

5. **Models and server** (`src/predict/models.c`, `src/predict/server.{c,h}`). Follow "Automatic
   setup" above.
   - The table of models and the table of downloads, with the sizes, revisions and hashes above.
   - Move downloading, checking and unpacking out of `language/install.c` into a module both use.
     Language servers keep working as they do. Everything runs on a thread of its own.
   - The model goes to `<name>.part`, with `curl -C -` to resume and `--speed-limit` to notice a
     stall instead of a total time limit. Check free space first; check the hash; then rename. One
     window downloads, under a lock, and the others wait. Quitting stops it; the next start resumes.
   - The socket is in `<data>/run`, created with mode 0700. If its path is too long for
     `sockaddr_un`, use a 0700 folder under `$TMPDIR`.
   - Start the server under an exclusive lock, only when `/health` does not answer on the socket,
     and remove a stale socket first. Record its process id, Wye's build of it and the model.
   - Every Wye using the server holds a shared lock on a second file. When quitting or changing
     model, the one that can make that lock exclusive stops the server, after checking that the
     recorded process is still `llama-server`. After a crash the next Wye joins the running server.
   - If it crashes, restart after 1, 2, 4... seconds; after five crashes in three minutes stop, and
     say where the log is. The log must not contain prompts.
   - Offer `sweep-1.5b` as described in "Choosing the model", and remember the answer.

6. **Display** (`src/app/predict.c`, `src/display`).
   - Give `dmap_set_inlays` an owner, so that hints and predictions are separate sets.
   - Show one hunk at a time, the nearest to the cursor. After it is accepted the next one is
     shown without a new request.
   - An insertion within a line is ghost text. Any other change is a small box beside the lines,
     with removed and added text in the theme's colors (add `prediction_added` and
     `prediction_removed`); removed text is also marked in place. The text must not jump.
   - A hunk that is out of sight is a hint at the edge of the view; the first Tab goes there, the
     second accepts.
   - Nothing is shown while the completion menu is open. `subtle` mode shows it only while Alt is
     held.

7. **Keys, actions and status bar.** `prediction-accept`, `prediction-accept-word`, `prediction-accept-line`,
   `prediction-dismiss`, `prediction-show`, `prediction-toggle`, `prediction-stats`,
   `prediction-model` (a picker with size and speed), `prediction-restart`,
   `prediction-delete-models`.
   - New keymap context `prediction`, active while one is visible, looked up after `completion`
     and before `editor`. An action that does not apply lets the key go on to the next context.
   - Tab and Alt+Tab accept (Alt+L outside macOS, where the system takes Alt+Tab); Ctrl+Cmd+Right
     and Ctrl+Cmd+Down accept a part on macOS; Escape dismisses.
   - With the cursor in leading whitespace Tab indents, and only Alt+Tab accepts.
   - The status bar segment and its menu, as in "Status bar" above. Reserve its width so that the
     text on the left is cut instead of drawn under it, and redraw only when its text changes.

8. **Checks.**
   - `tests/fake_model.c`, an HTTP server with scripted answers: normal, slow, cut short, garbage,
     closed half way. Use it in unit tests and in a new `make smoke-predict`, like `fake_lsp`.
   - Tests for: a late answer dropped; typing along; a remote edit inside and outside the window
     while a prediction is shown; one undo step after accepting; two replicas that converge;
     hints and predictions together.
   - Tests for the setup, with a local folder in place of the network and `fake_model` in place of
     `llama-server`: wrong hash, interrupted and resumed download, no space, two processes that
     share one server, a stale socket, a server that crashes, a change of model.
   - Tests for the status text in every state, with and without `timings`.
   - `make predict`: run at least 30 cases from `tests/data/predict/` (edits, window, expected
     result) against the real server. Print exact matches, unwanted changes on the "nothing to do"
     cases, and median and 90th percentile time, for each model. Also check that Zed's
     `sample.prompt` gives `sample.output` with the Zeta file. Not part of CI.

9. **Document.** Write `docs/phase-12a-edit-predictions.md` like the other phase documents, with
   measured numbers, and update the README.

**Not now:** virtual rows for multi-line ghost text, definitions from the language server in the
prompt, remote providers and HTTPS, predictions in other files, updating the server on its own. Keep the interfaces open to them; write no code for them.

**Done when**

- On a Mac that has neither llama.cpp nor a model, setting `"enabled": true` leads to a first
  prediction with no other step, for `zeta-2.1` and for `sweep-1.5b`.
- On an M1 Pro with `sweep-1.5b`, a prediction appears within 700 ms of a pause in typing at the
  median, and 1.2 s at the 90th percentile. The same numbers for `zeta-2.1` are measured and
  written down; if its median is over 1.5 s, say so in the phase document.
- Adding a field to a struct offers the change to the function below it, accepted with Tab and
  undone with one Cmd+Z.
- Typing is as smooth as with predictions off, also during the download and when the server is
  killed half way.
- After quitting the last window no `llama-server` is left running.
- `make test`, `make smoke`, `make smoke-lsp` and `make smoke-predict` pass.

---

## Sources

- Zed: zed.dev/docs/ai/edit-prediction, zed.dev/blog/zeta2, zed.dev/blog/zeta2-1.
- Models, on huggingface.co: zed-industries/zeta-2, zed-industries/zeta-2.1 (with its
  `sample.prompt`), sweepai/sweep-next-edit-1.5B and -0.5B (with their `run_model.py`),
  sweepai/sweep-next-edit-v2-7B, mradermacher/zeta-2.1-GGUF.
- llama.cpp: releases v1.1.1 and b12977 on github.com/ggml-org/llama.cpp, `llama-server --help`.
- Sweep's announcement: news.ycombinator.com/item?id=46713106. Its blog post could not be read.
