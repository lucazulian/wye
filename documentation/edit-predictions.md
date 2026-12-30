# Edit predictions

While you type, a model running on your own machine is asked what your next edit will be,
anywhere near the cursor. The proposed change is shown without moving the cursor, and enters the
text only when you accept it. Nothing is sent over the network: the model runs locally, in a
`llama-server` that Wye downloads and starts for you.

![A field added to a struct, and the change it calls for in the function below offered as ghost text](screenshots/edit-predictions.png)

Edit predictions are **off by default**. They are separate from the inline completions of the AI
provider (see [ai-agent.md](ai-agent.md)): while predictions are on, those completions are not
asked for.

Keys are written for macOS. On Linux, Cmd is Control.

## Turning it on

Either:

- choose **Edit > Edit Predictions > Turn On or Off**. When the model is not downloaded yet,
  Wye first says how large the download is and asks before starting it; or
- set `"edit_predictions": { "enabled": true }` in your `settings.json`.

Wye then:

1. downloads `llama-server` (a build of llama.cpp for your system) and the model, into
   `predict/` under the data folder;
2. checks both against SHA-256 sums pinned in Wye, and deletes a file that does not match;
3. starts the server on a Unix socket in a folder only you can open, and connects to it.

Nothing else leaves the machine: the two downloads are the only network traffic. A download
that is interrupted resumes next time. Before downloading, Wye checks that there is room for the
file and 2 GB more.

The data folder is `$WYE_DATA_DIR`, else `$WYE_CONFIG_DIR/data`, else `$XDG_DATA_HOME/wye`, else
`~/.local/share/wye`. Under it:

| Path | What it holds |
| --- | --- |
| `predict/models/` | The downloaded models |
| `predict/llama-<version>/` | The downloaded `llama-server` |
| `predict/state.json` | What you chose from the menus (on or off, the model) |
| `run/` | The server's socket, lock files and its log, `<model>.log` (a private folder under `$TMPDIR` instead, when the path is too long for a socket) |

All Wye windows share one server. The last window to quit stops it. The server goes to sleep
after ten minutes without requests.

## Models

| `model` | Download | Notes |
| --- | --- | --- |
| `zeta-2.1` (default) | 5.1 GB | The larger model; for fast machines with 32 GB of memory |
| `sweep-1.5b` | 1.5 GB | Small and quick |
| `custom` | none | A GGUF file of your own, or a server already running (see Settings) |

When the machine has less than 16 GB of memory, or when `zeta-2.1` takes more than 1.5 seconds
at the median after 20 answers, Wye offers once to switch to `sweep-1.5b`.

`llama-server` is downloaded for macOS (Apple silicon and Intel) and Linux (x86-64 and ARM64,
Vulkan builds). On other systems, set `server_path` to a `llama-server` of your own.

## Using it

### What is shown

- **An insertion within one line** appears as ghost text at its place.
- **Whole lines added** between the lines that are there appear as ghost lines, where they
  would be: the lines below move down to make room, and the line numbers skip them. This holds
  for lines added before a line, and for text added at the end of a line that goes on over
  more lines; the part that stays on that line is ghost text there.

  ![A comment that asks for a function, and the function offered under it as three ghost lines](screenshots/edit-prediction-lines.png)

- **Any other change** (text replaced or removed, or new lines in the middle of a line)
  appears in a box beside the lines, showing what they become. Added text
  has the theme color `prediction_added` behind it; text that would go away is marked in place
  with `prediction_removed`. The text itself does not move. The box shows at most 12 lines.
- **A change outside the view** is a hint at the top or bottom edge. The first Tab moves the
  cursor there, the second accepts it.
- A prediction with several changes shows the one nearest to the cursor. Accepting it shows the
  next one without asking the model again.
- Nothing is shown while the completion menu is open.
- With `"mode": "subtle"`, predictions are shown only while Alt is held.

An accepted change is one undo step. Typing the beginning of a proposed insertion keeps the rest
of it on screen without asking the model again.

### Keys

These keys work only while a prediction is on screen (keymap context `prediction`, looked at
after the completion menu and before the editor).

| Key | Action | What it does |
| --- | --- | --- |
| Tab | `prediction-accept` | Take the change shown. With only blanks before the cursor, Tab indents instead |
| Alt+Tab, Alt+L | `prediction-accept` | The same, also in leading blanks |
| Ctrl+Cmd+Right | `prediction-accept-word` | Take the next word of an insertion |
| Ctrl+Cmd+Down | `prediction-accept-line` | Take the next line of an insertion |
| Escape | `prediction-dismiss` | Drop the prediction |

### Actions and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `prediction-accept` | Tab, Alt+Tab, Alt+L | Edit > Edit Predictions > Accept | Take the change shown |
| `prediction-accept-word` | Ctrl+Cmd+Right | Edit > Edit Predictions > Accept Word | Take the next word |
| `prediction-accept-line` | Ctrl+Cmd+Down | Edit > Edit Predictions > Accept Line | Take the next line |
| `prediction-dismiss` | Escape | Edit > Edit Predictions > Dismiss | Drop the prediction |
| `prediction-show` | | Edit > Edit Predictions > Predict Here | Ask the model now |
| `prediction-toggle` | | Edit > Edit Predictions > Turn On or Off | Turn predictions on or off |
| `prediction-model` | | Edit > Edit Predictions > Choose Model… | Choose the model |
| `prediction-restart` | | Edit > Edit Predictions > Restart the Model's Server | Restart `llama-server` |
| `prediction-stats` | | Edit > Edit Predictions > Show Statistics | Show the numbers of the answers so far |
| `prediction-delete-models` | | Edit > Edit Predictions > Delete Downloaded Models… | Delete every downloaded model (asks first) and turn predictions off |
| `prediction-menu` | | Click on the status bar segment | Open the menu below |

### The status bar

A segment on the right of the status bar shows the state: for example
`zeta-2.1: downloading 42% of 5.1 GB`, `starting`, `ready`, then the numbers of the last answer
(`in 980 (78 new)  out 90  45 tok/s  2.4 s`), dimmed while waiting, `asleep` after ten idle
minutes, and the reason in red when something failed. In a narrow window it shrinks, then goes.

Clicking it opens a menu: Choose Model…, Pause Edit Predictions (or Turn On Edit Predictions),
Predict Here, Restart the Model's Server, Show Statistics, Delete Downloaded Models….

What you choose from the menus is kept in `predict/state.json`, and holds for as long as
`settings.json` says what it said when you made the choice. Wye never rewrites `settings.json`.

## Settings

All keys are optional, under `"edit_predictions"` in your own `settings.json` (see
[settings.md](settings.md)).

```jsonc
{
    "edit_predictions": {
        // Turn predictions on: downloads what is missing and starts the model.
        // Default: false.
        "enabled": false,
        // "eager" (default): shown as soon as they arrive.
        // "subtle": shown only while Alt is held.
        "mode": "eager",
        // "zeta-2.1" (default, 5.1 GB), "sweep-1.5b" (1.5 GB) or "custom".
        "model": "zeta-2.1",
        // false: never download; use only what is already in the data folder.
        // Default: true.
        "download": true,
        // A llama-server of your own instead of the download. Default: "" (download one).
        "server_path": "",
        // Languages never sent to the model, by the name shown in the status bar
        // ("markdown", "python", ...). Default: [].
        "disabled_languages": [],
        // Files never sent to the model, not even as edit history. "**" crosses folders.
        // Default: the three below. [] sends every file.
        "disabled_globs": ["**/.env*", "**/*.pem", "**/*.key"],
        // Read only with "model": "custom", and then required. Give either "model_path" or
        // "api_url", one of the two.
        "custom": {
            // The prompt format the model was trained on: "sweep" (default) or "zeta2_1".
            "prompt_format": "sweep",
            // Size of the prompt, 200..16000 (clamped). Default: 2000.
            "max_prompt_tokens": 2000,
            // Wait after a keystroke before asking, in ms, 0..5000 (clamped). Default: 75.
            "debounce_ms": 75,
            // A GGUF file for Wye to serve with llama-server.
            "model_path": "/path/to/model.gguf",
            // Or, instead of model_path, a server that is already running on this machine:
            // http:// on 127.0.0.1 (any 127.x.x.x), localhost or ::1, with no path.
            // "api_url": "http://127.0.0.1:8080",
            // The model name sent to that server. Default: "".
            // "model": "name",
        },
    },
}
```

A setting that is wrong (an unknown `mode`, `model` or `prompt_format`, `custom` missing, both or
neither of `model_path` and `api_url`, an `api_url` that is not local) turns predictions off,
and the status bar says why.

The theme colors `prediction_added` and `prediction_removed` (see [themes.md](themes.md)) set
how changes in the box are marked.

## How it works

- **What is sent to the model**: the last few bursts of your own edits in the file, a window of
  about 10 lines above and below the cursor, and a larger excerpt of the file around it. Edits
  made by others in a shared session, by reloading from disk or by a formatter are not part of
  the history. Files left out by `disabled_languages` or `disabled_globs`, and files over 10 MB,
  are never sent.
- **Checking the answer**: the model's answer is only ever text to compare. An answer is
  dropped when it was cut short, is not valid UTF-8, changes nothing or only blanks, undoes your
  last edit, or adds more than 20 lines.
- **Requests** run in the background and never block typing. A new keystroke cancels the request
  in flight. A request is given up after 30 seconds.
- **The server**: started with `--offline`, so it fetches nothing itself. Its output goes to a
  log in `run/` under the data folder. A server that dies is started again, after waits that
  double; after five restarts in three minutes Wye stops and names the log.
- **Trust**: predictions are configured only in your own settings, never by a project. The
  downloads are checked against pinned SHA-256 sums before they are used. A `server_path` or
  `model_path` you give is run or loaded as it is.

## Checking a model: `make predict`

For those who build Wye from source, `make predict` runs a real `llama-server` and model against
a set of cases in `tests/data/predict/cases` and prints how many matched, how many made unwanted
changes, and the median and 90th percentile of the answer times. See [building.md](building.md).

```sh
make predict MODEL=sweep-1.5b   # or MODEL=zeta-2.1
```

| Variable | Meaning |
| --- | --- |
| `MODEL` | `sweep-1.5b` (default) or `zeta-2.1` |
| `PREDICT_DATA` | Where the downloads go. Default: `build/predict` |
| `LLAMA_SERVER` | A `llama-server` already installed, used instead of downloading one |

It needs the network for the downloads (1.5 GB or 5.1 GB).

## Limits

- Not yet run against a real `llama-server` and model where it was built: speed and quality of
  the answers are unverified.
- Predictions are for the file with the cursor only. Nothing from the language server goes into
  the prompt. There is no remote provider.
- New lines in the middle of a line, and any change that replaces text, are shown in the box,
  not as ghost lines. Ghost lines are not wrapped and have no syntax colors: they are drawn in
  the color of inlays (`inlay`). Their drawing is application code that no headless test
  reaches: where they go is tested (`predict_layout`), and that they show and are taken by
  `make smoke-predict`. The box shows at most 12
  lines.
- Two windows that use `custom` models with different files share one server, so the second
  gets the first one's model.
- The statistics are one line in the status bar, cut in a narrow window.
