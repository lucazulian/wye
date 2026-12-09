# Phase 12a: Edit predictions

While you type, a model running on this machine is asked what the next edit is, anywhere near
the cursor. The answer is shown without moving the cursor and enters the buffer only when it is
accepted. The design, the choice of models and the prompt formats are in
[EDIT_PREDICTIONS.md](EDIT_PREDICTIONS.md); this document says what was built from it.

**Exit criteria** (the "Done when" list of that note):

| Criterion | State |
| --- | --- |
| With neither llama.cpp nor a model, `"enabled": true` leads to a first prediction | **Not shown.** The download, the checksum, the start and the sharing of the server are tested with a local folder as the network and `tests/fake_model.c` as the server. No real `llama-server` and no real model was downloaded or run where this was built. |
| `sweep-1.5b` within 700 ms at the median, 1.2 s at the 90th percentile; numbers for `zeta-2.1` | **Not measured.** `make predict` prints them. |
| Adding a field to a struct offers the change to the function below, Tab accepts, one undo reverts | **Met with the scripted model**: `make smoke-predict` and `predict_engine_field_added_then_accepted_and_undone`. |
| Typing as smooth as with predictions off | Requests, downloads and the server's start never run on the main thread. Not measured with a real model loaded. |
| No `llama-server` left after the last window quits | **Met with the scripted server**: `make smoke-predict` fails if its process is still there; `predict_server_is_downloaded_started_shared_and_stopped`. |
| `make test`, `make smoke`, `make smoke-lsp`, `make smoke-predict` pass | See Verification. |

## Using it

Off by default. Turn it on in the settings (your own, not a project's):

```json
"edit_predictions": { "enabled": true }
```

or with Edit > Edit Predictions > Turn On or Off, which first says how large the download is.
Wye then downloads `llama-server` and the model into its data folder
(`$WYE_DATA_DIR`, else `~/.local/share/wye`, under `predict/`), checks both against pinned
SHA-256 sums, starts the server on a Unix socket and connects. Nothing leaves the machine but
those two downloads.

| Keys (macOS) | Action |
| --- | --- |
| Tab | `prediction-accept`: take the change shown. With only blanks before the cursor Tab indents instead |
| Alt+Tab, Alt+L | The same, also in leading blanks |
| Ctrl+Cmd+Right | `prediction-accept-word`: the next word of an insertion |
| Ctrl+Cmd+Down | `prediction-accept-line`: the next line of an insertion |
| Escape | `prediction-dismiss` |

These keys are in the keymap context `prediction`, which is looked at only while a change is on
screen, after the completion menu and before the editor. Other actions, all in the palette and
under Edit > Edit Predictions: `prediction-show` (ask now), `prediction-toggle`,
`prediction-model`, `prediction-restart`, `prediction-stats`, `prediction-delete-models`.

What is shown:

- An insertion within one line is ghost text at its place.
- Any other change is a box beside the lines with what they become; what is added has the
  theme's `prediction_added` behind it, and what goes away is marked in the text with
  `prediction_removed`. The text itself does not move.
- A change outside the view is a hint at the top or bottom edge. The first Tab moves the cursor
  there, the second accepts.
- A prediction with several changes shows the nearest to the cursor; accepting it shows the next
  without asking the model again.
- Nothing is shown while the completion menu is open. With `"mode": "subtle"` it is shown only
  while Alt is held.

An accepted change is one undo step. Typing the beginning of an insertion keeps the rest of it
on screen and asks nothing.

The status bar has a segment on the right: `zeta-2.1: downloading 42% of 5.1 GB`, `starting`,
`ready`, then the numbers of the last answer (`in 980 (78 new)  out 90  45 tok/s  2.4 s`), dimmed
while waiting, `asleep` after ten idle minutes, and the reason in the `bad` color when something
failed. In a narrow window it shrinks to the name and the time, then goes. A click opens a menu:
choose the model, pause, ask here, restart the server, statistics, delete the downloaded models.

Settings (all under `"edit_predictions"`, listed in
[settings.example.jsonc](settings.example.jsonc)): `enabled`, `mode` (`eager` or `subtle`),
`model` (`zeta-2.1`, `sweep-1.5b` or `custom`), `download` (false: use only what is there),
`server_path` (a `llama-server` of your own), `disabled_languages`, `disabled_globs` (by default
`**/.env*`, `**/*.pem`, `**/*.key`), and `custom` with `prompt_format` (`sweep` or `zeta2_1`),
`max_prompt_tokens`, `debounce_ms` and either `model_path` (a GGUF file Wye serves) or `api_url`
(a server already running, `http://` on a loopback address only) with `model`.

While predictions are on, the model provider's inline completions (phase 12) are not asked.

## Design

```
src/predict/history.c   the last 8 bursts of local edits, as the model is told of them
src/predict/prompt.c    window, excerpt, the two prompt formats, parsing and checking the answer
src/predict/predict.c   the engine: when to ask, what to do with the answer, the status text
src/predict/models.c    the models, the builds of llama-server, the settings
src/predict/server.c    download, checksum, start, share and stop the server
src/app/predict.c       what is typed, what is shown, keys, menu
```

`src/predict` is headless (`wye_predict`, linking `wye_ai` for its HTTP client).

- **History.** Local edits only, grouped in bursts that end after 1 s without typing, when the
  cursor goes more than 8 lines away, when the file changes or when something else edits the
  text. A burst is its old and new lines with 2 lines of context, at most 2 KB; a burst that
  cancels out is dropped. The application tells typing from the rest by the replica of the
  operations: a remote edit, a reload from disk and a formatter's edit interrupt the history and
  are not part of it. Files that `disabled_languages` or `disabled_globs` leave out are never
  sent, not even as history.
- **Prompt.** The window is 10 lines above and below the cursor (2 KB at most); the excerpt is
  160 lines starting at a multiple of 40, frozen so that the server's cache of the prompt stays
  valid, and taken again when the window leaves it or after 2 s of rest. The budget is counted as
  bytes / 3; old edits go first, then the excerpt shrinks. Both formats are built byte for byte
  as the stored files in `tests/data/predict`.
- **Answer.** The rewritten window is compared with the window by lines; lines changed into as
  many lines are taken one by one; each change is trimmed of what the two sides share, at
  grapheme boundaries. An answer is rejected when it was cut short, is not UTF-8, holds a
  special token, changes nothing or only blanks, undoes the last burst or adds more than 20
  lines. The model's output is only ever text to compare.
- **Engine.** Polled once per loop. One request at a time over `src/net/http` (TCP or a Unix
  socket, a server-sent event stream); a local edit closes the connection of the request in
  flight. Warm-up requests (`max_tokens` 1) are sent when the excerpt changes and are left to
  finish. An answer is used only if the text is still what it was asked for, or if what was
  typed since is the beginning of what it adds. Changes are kept as anchors. A request is given
  up after 30 s; an unreachable server is said once and tried again after 1, 2, 4... 60 s.
- **Server.** A thread of its own does everything slow. `curl` downloads to `<file>.part`,
  resumes it, and gives up on a stall, not on a total time; the free space is checked first (the
  file and 2 GB more); the SHA-256 is checked before the file gets its name, and a file that
  does not match is deleted. One window downloads under a lock and the others wait.
  The socket is `<data>/run/<model>.sock` in a folder of mode 0700 (under `$TMPDIR` when the path
  does not fit a socket address). The server is started under an exclusive lock, only when
  `/health` does not answer, detached, with `--offline` and its output in `<model>.log`; its
  process id, program and process group are recorded. A server is the only process of the
  group it was started in, so the recorded process in the recorded group is that server,
  whatever it is called at the moment: a program that was just downloaded takes seconds to
  start, and must not be taken for dead and started a second time. Each window holds a shared
  lock; the one that can make it exclusive when leaving stops the server it finds that way.
  A server that runs but does not answer is ended before another is started. A server that dies is started again after 1, 2, 4... seconds, and after five
  times in three minutes Wye stops and names the log.
- **Display.** Inlays have an owner (`dmap_set_inlays_of`), so the language server's hints and
  the ghost text are separate sets. The box and the edge hint are drawn over the view.
- **Choices.** What is chosen from the menus (on or off, the model, having been offered
  `sweep-1.5b`) is kept in `<data>/predict/state.json`, and holds for as long as the settings
  file says what it said when the choice was made. Wye never rewrites `settings.json`.
  `sweep-1.5b` is offered once when the machine has less than 16 GB, or when the median answer
  of `zeta-2.1` is over 1.5 s after 20 answers.

## Verification

- `build/debug/wye_tests predict_`: 23 tests. History; both prompts against stored files; the
  diff; both answer formats; settings and globs; the engine against `tests/fake_model.c` (a
  change accepted and undone in both formats, typing along, a late answer, a remote edit inside
  and outside the window, changes one at a time, answers cut short, garbage, a closed
  connection, a dead server, warm-ups, the status numbers with `timings` and with `usage`); two
  replicas converging after an accepted change; hints and predictions as separate inlays.
  Setup: a wrong checksum, a resumed download, no space, a missing file, two users of one
  server, a stale socket, a server that is killed, a server that takes seconds to start (with
  a second window arriving meanwhile, and with a quit before it is up), a server of the
  person's own.
- `make smoke-predict`: the real editor, hidden, with `fake_model` started as `llama-server`
  through `server_path` and a `custom` model file. Ghost text taken with Tab and undone in one
  step; a rename shown in a box and taken change by change with Alt+Tab; Escape; no server left
  at the end.
- `make predict MODEL=sweep-1.5b` (or `zeta-2.1`): against a real server, 12 cases from
  `tests/data/predict/cases` (8 with an expected result, 4 where nothing should change). Prints
  exact matches, unwanted changes, the median and the 90th percentile. `LLAMA_SERVER=path` uses
  an installed server; `PREDICT_DATA=dir` says where downloads go (default `build/predict`).
  **Not run where this was built.**

## Limits

- Never run against a real `llama-server` or a real model: the pinned sums and addresses of
  `models.c`, the server's flags, the speed and the quality of the answers are unverified. The
  way Zeta says "no change", and where it puts the cursor, follow Zed's sample only.
- `make predict` has 12 cases, not the 30 the note asks for, and does not replay Zed's
  `sample.prompt`.
- The HTTP client is `src/net/http` (moved there from `src/ai` in phase 15), not a new
  `src/platform/http`, and has no fuzz target of its own beyond the existing ones for its
  parsers. The answer parser has no fuzz target.
- Downloading was not moved out of `language/install.c` into a shared module; `server.c` has its
  own.
- A change that adds lines is shown in the box, not as ghost lines. The box shows at most 12
  lines. A removed range that wraps is marked on its first row only.
- Two windows using `custom` models with different files share the socket named `custom`, so
  the second gets the first one's model.
- Predictions are for the file with the cursor only; nothing from the language server goes into
  the prompt; no remote provider.
- The statistics are a line in the status bar, cut in a narrow window.
