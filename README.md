<img src="docs/logo/05-fiume.svg" alt="Wye logo" width="96">

# Wye

A code editor written from scratch in C11, with real-time collaboration designed in from the
first line: the text buffer is a CRDT, positions are anchors, and every edit is a serializable
operation. The full plan is in [docs/PROMPT.md](docs/PROMPT.md); a second plan,
[docs/AGENTIC_PROMPT.md](docs/AGENTIC_PROMPT.md), covers what to add on top of it to reach the
agent workspace features of Delta, and is not implemented.
[docs/backup/CONTAINERS_PROMPT.md](docs/backup/CONTAINERS_PROMPT.md), a Docker and Compose
graph, was built as phase 15.

Phases 0 to 9 are done; the debugger, network collaboration, the AI agent, edit predictions,
extensions, the review, data sources and containers are built and tested by machine, some not
yet with a real counterpart (see the table). Today Wye is a code editor with a project
workspace:

- **Editing**: multiple cursors, find and replace, soft wrap, folds, inlay hints, panes and tabs
  that can be split, dragged and pinned, settings, keymap, themes and icon themes in files.
- **Languages**: syntax highlighting, folding, outline (panel, breadcrumbs, sticky lines) and
  indentation from tree-sitter for C, C++, Rust, JavaScript, TypeScript, TSX, Python, Elixir,
  Erlang, Go, Zig, Ruby, R, Lua, Clojure, Gleam, Roc, Haskell, OCaml, Lean, Bash, HTML, CSS,
  SCSS, Less, Dockerfile, Makefile, JSON, YAML, TOML, Markdown, LaTeX, SQL and tree-sitter
  queries.
  Completion, diagnostics, navigation, call and type hierarchies, rename, formatting, code
  lenses and the uses of a name from language servers, which Wye downloads by itself; several
  servers for one language, and folders added to the project, are supported. Spell
  checking of comments, strings and text, with the system's word lists.
- **Project**: file tree (move, copy, duplicate, drag and drop), fuzzy file finder, project
  search and replace in one editable tab, image, Markdown and SVG previews.
- **Tools**: a terminal (search in the output, lines laid out again on resize), tasks, tests
  run from the gutter (Python, Rust, Go) with their results, git (staging by change or line, commits and amend, branches, stashes, the log
  with its graph, conflicts solved in the file, blame), a review of a change
  against any base with comments, a debugger (Debug Adapter Protocol), PostgreSQL data sources
  (a Database panel, table grids whose cells can be changed and submitted, SQL consoles), an
  HTTP client for `.http` request files, and the Docker containers of the machine as a graph by
  Compose project, with their links, stats, logs, shells and actions.
- **Working with others and with models**: a folder shared over the network through a relay
  that cannot read the traffic, a remote folder edited over ssh or inside a container
  (`wye-host` on the far side), an AI agent that follows the project's rules file
  (`AGENTS.md`, `CLAUDE.md`...; setting `ai.project_rules`) and proposes multi-file changes,
  deletions and renames reviewed hunk by hunk (with MCP servers and external agents), edit predictions from a local model, voice
  input (dictation and spoken commands through Whisper on the machine), and extensions in
  WebAssembly that bring languages, themes, icon themes and commands.

| Phase | Document | State |
| --- | --- | --- |
| 0 | [Foundations](docs/phase-0-foundations.md) | done |
| 1 | [CRDT buffer](docs/phase-1-crdt-buffer.md) | done |
| 2 | [Rendering](docs/phase-2-rendering.md) | done |
| 3 | [Editor view](docs/phase-3-editor-view.md) | done, needs hands-on use |
| 4 | [UI and workspace](docs/phase-4-ui-workspace.md) | done, needs a week of real use |
| 4+ | [Early collaboration test](docs/backup/early-collaboration.md) | done |
| 5 | [Syntax](docs/phase-5-syntax.md) | done |
| 6 | [Language servers](docs/phase-6-lsp.md) | done |
| 7 | [Project search and multibuffer](docs/phase-7-multibuffer.md) | done |
| 8 | [Terminal and tasks](docs/phase-8-terminal.md) | done, needs hands-on use |
| 9 | [Git](docs/phase-9-git.md) | done; Wye's own commits still to be made with it |
| 10 | [Debugger](docs/phase-10-debugger.md) | built; checked with a scripted adapter and `lldb-dap`, not yet on a real crash of Wye |
| 11 | [Collaboration over the network](docs/phase-11-collaboration.md) | built; checked with five processes on one machine, not yet between two networks |
| 12 | [AI agent](docs/phase-12-ai.md) | built and tested with a scripted model; not yet run with a real one |
| 12a | [Edit predictions](docs/phase-12a-edit-predictions.md) | built and tested with a scripted model; not yet run with a real one |
| 12b | [Voice input](docs/phase-12b-voice-input.md) | built; checked with a scripted whisper-server, and with real whisper-servers (Homebrew's and one Wye built) and synthetic speech; not yet with a real microphone |
| 13 | [Extensions](docs/phase-13-extensions.md) | done |
| C1-C5 | [Agent control plane](docs/phase-c-agent-control-plane.md) | built: threads kept, unseen marks, a worktree per thread, commands with permission modes and a sandbox, `wye ctl`; tested with scripted agents on macOS, the Linux sandbox not run |
| G1-G4 | [Review](docs/phase-g1-g4-review.md) | built; checked on a temporary repository, not yet on a real 32-file branch |
| 14 | [Data sources](docs/phase-14-data-sources.md) | built; checked against a scripted server and PostgreSQL 18.6, not yet with 1Password |
| 15 | [Containers](docs/phase-15-containers.md) | built; checked with a scripted Engine API (34 containers) and the real Docker |
| T1-T3 | [Application tests](docs/phase-t-application-tests.md) | assertions, named targets, runner, fixtures and controlled clock built; 60 tests, not the whole inventory; T4-T10 not started |

## Documentation

The user documentation is in [documentation/](documentation/README.md), one page per feature,
each with its keys, menus and settings. Start from:

| Page | What it covers |
| --- | --- |
| [Building and running](documentation/building.md) | Dependencies, `make` targets, presets, the macOS app |
| [Command line](documentation/command-line.md) | Flags of `wye`, `wye-relay` and `wye-host`, environment variables |
| [Application tests](documentation/testing.md) | `make app-test`, and how to write a test of the editor |
| [Settings](documentation/settings.md) | Where the files are, how they are read, every general setting |
| [Keymap](documentation/keymap.md) | `keymap.json` and every default key |
| [Themes](documentation/themes.md) | Built-in themes, theme files, overrides |
| [Icon themes](documentation/icon-themes.md) | Wye's file icons, and icon themes that replace them |
| [Commands and menus](documentation/commands-and-menus.md) | The command palette, the menus, every action |

The other pages (editing, display, projects and files, search, previews, languages, language
servers, local history, terminal and tasks, git, review, debugger, data sources, containers, telemetry,
collaboration, AI agent, edit predictions, extensions) are listed in
[documentation/README.md](documentation/README.md).
How each part is designed and verified is in [docs/](docs), one document per phase.

## Building

Needs a C11 compiler (clang or gcc), CMake 3.20+, Ninja and OpenSSL 3, used for TLS only. The
graphical application also needs SDL3, FreeType and HarfBuzz; without them only the headless
modules and tests are built. Working on Wye also needs `clang-format`, which formats every
change. tree-sitter and its grammars are vendored in `third_party/`. On
macOS the build takes Homebrew's `openssl@3` even when a newer `openssl` is linked; set
`OPENSSL_ROOT_DIR` to use another. The details are in
[documentation/building.md](documentation/building.md).

```sh
brew install cmake ninja pkg-config openssl@3 sdl3 freetype harfbuzz clang-format  # macOS
sudo apt-get install cmake ninja-build libssl-dev clang-format                      # Debian, Ubuntu
sudo dnf install cmake ninja-build openssl-devel clang-tools-extra                  # Fedora

make                 # build with ASan + UBSan             -> build/debug
make test            # unit tests + fuzz smoke tests under ASan/UBSan, then under TSan
make release         # optimised build without sanitizers -> build/release
make run FILE=path   # optimised build, open a file or folder -> build/release/wye
make app             # macOS: build/Wye.app, with its icon, for the Dock or /Applications
make app-test        # the application tests, tests/app/<area>/*.wye, in parallel (needs a display)
make smoke           # drive the app with scripted input under ASan + UBSan (needs a display)
make smoke-lsp       # the same for language server features, with a scripted server
make smoke-menus     # menu bar, context menus, file commands, switching project
make smoke-preview   # the image viewer, the Markdown preview and the SVG preview
make smoke-keycast   # the keystrokes overlay: keys shown, toggled, faded, its settings
make smoke-search    # a replacement across 20 files, reviewed in one tab
make smoke-terminal  # a shell, vi, find in the output and a task
make smoke-tests     # Go tests run from the gutter: a failure, run again, results (needs go)
make smoke-git       # staging, commits and branches on a temporary repository
make smoke-review    # a branch reviewed: files marked, a comment, the guide, an edit through it
make smoke-share     # two instances editing one file over a socket
make smoke-debug     # breakpoints, stepping and variables, with a scripted debug adapter
make smoke-collab    # relay, host and guest, with the relay hanging up four times
make smoke-remote    # a folder opened over a scripted ssh and in a scripted container
make smoke-agent     # a scripted model proposes a multi-file change, accepted hunk by hunk
make smoke-control   # a shell script drives a running Wye with `wye ctl`: a thread in a worktree
make smoke-predict   # edit predictions, with a scripted model in place of llama-server
make smoke-voice     # dictation and spoken commands, with a scripted whisper-server and a WAV file
make smoke-ext       # an extension brings a language, a theme and commands
make smoke-db        # the Database panel, a table and a SQL console, against a scripted server
make smoke-containers  # the Containers tab against a scripted Docker: graph, stop, detail, logs
make collab-soak     # five processes typing at each other (DURATION=seconds)
make pg              # data sources against a real PostgreSQL started for the run (initdb on the PATH)
make docker          # the Containers tab's engine against the real Docker, on a throwaway project
make predict         # edit predictions against a real model (downloads 1.5 GB; MODEL=zeta-2.1: 5.1 GB)
make lsp             # check the language server client with the installed clangd
make dap             # check the debugger with the installed lldb-dap
make servers         # download every language server Wye knows and try it
make fuzz            # every fuzz target for 30 s (FUZZ_SECONDS=...)
make converge        # the long CRDT convergence run (DURATION=seconds, default one hour)
make properties      # every property test with 20 times its cases (PROP_SCALE=...)
make mutate SRC=src/text/rope.c FILTER=rope_   # mutation testing of one file (Python 3)
make coverage        # which lines the tests run: a table per file, build/coverage/html (clang)
make format-check    # lines changed since main (BASE=...) must be clang-formatted, as in CI
make werror          # the debug build with warnings as errors, as CI -> build/werror
make check           # format-check, werror, test, app-test and every smoke target, in turn
make clean           # remove build/
```

## Using the editor

```sh
build/release/wye .                             # open a folder as a project
build/release/wye src/text/buffer.c             # open one file
build/release/wye --line 120 src/text/rope.c    # open a file at a line
build/release/wye --demo-peer file              # a simulated second replica types along
build/release/wye --host /tmp/s file            # share a file with a second wye (--join /tmp/s)
build/release/wye-relay --port 4747             # a relay for collaboration over the network
build/release/wye-host --relay HOST:4747 .      # share a folder without a window; prints an invitation
build/release/wye --bench 10 big-file.c         # auto-scroll, print frame statistics
build/release/wye --bench 10 --bench-containers . # the Containers tab on 200 generated containers
build/release/wye --hidden --script s.txt .     # feed scripted input (for checks)
```

Cmd+P finds a file, Cmd+Shift+P lists every command (Ctrl in place of Cmd outside macOS).
Every command is a named action, reachable from the palette, the menus and the keymap; they are
all listed in [documentation/commands-and-menus.md](documentation/commands-and-menus.md), and
the default keys in [documentation/keymap.md](documentation/keymap.md). Every flag and
environment variable is in [documentation/command-line.md](documentation/command-line.md).

## Configuring the editor

Configuration is a few JSON files (comments and trailing commas allowed) in one folder: the
first of `$WYE_CONFIG_DIR`, `$XDG_CONFIG_HOME/wye` and `~/.config/wye`. Wye watches them and
applies a change within a second, without a restart. A missing key keeps its default, an
unknown key is ignored, a number out of range is brought into range, and a file that does not
parse is reported in the status bar.

| File | What it holds | Opened by | Documented in |
| --- | --- | --- | --- |
| `settings.json` | Every setting; write only what you change | Cmd+, (`open-settings`) | [Settings](documentation/settings.md) |
| `keymap.json` | Your key bindings, which win over the defaults | `open-keymap` | [Keymap](documentation/keymap.md) |
| `themes/NAME.json` | Your themes | | [Themes](documentation/themes.md) |
| `icon_themes/NAME.json` | Your icon themes, with their SVG files beside them; `"icon_theme": "NAME"` picks one | | [Icon themes](documentation/icon-themes.md) |
| `tasks.json`, `debug.json` | Tasks and debug configurations for every project | | [Terminal and tasks](documentation/terminal-and-tasks.md), [Debugger](documentation/debugger.md) |
| `extensions/` | Installed extensions | | [Extensions](documentation/extensions.md) |
| `containers/layout.json` | Where you dragged cards of the Containers tab (positions only) | | [Containers](documentation/containers.md) |

A project can add its own `.wye/tasks.json`, `.wye/debug.json` and `.wye/data_sources.json`;
there are no per-project settings. Nothing a project defines (its servers, tasks, extensions
with native code) runs before you trust the folder. Downloaded language servers and models go
to a separate data folder (`$WYE_DATA_DIR`, else `~/.local/share/wye`).

A short `settings.json`:

```jsonc
// ~/.config/wye/settings.json
{
    "font_size": 14,
    "font": "JetBrains Mono",
    "theme": "wye-light",           // or "catppuccin-mocha", "gruvbox-dark", "nord-light"...
    "soft_wrap": true,
    "remove_trailing_whitespace_on_save": true,
    "ensure_final_newline_on_save": true,
    "languages": {
        "c": { "tab_width": 8 },
        "go": { "use_tabs": true, "format_on_save": true },
    },
    "keystrokes": true, // show the keys being pressed, for screencasts
    "ui_font": "text", // the interface in the text's font; default: the system's
    "tabs": { "font_size": 12, "git_status": true },
    "file_tree": { "auto_fold_dirs": false }, // a row for every folder
    "terminal": { "font": "Iosevka" },
    "wrap_guides": [80],
    "theme_overrides": { "tab_bar": "#1e2127", "pane_divider": "#3e4451" },
}
```

Most of the look can be changed: tabs, the file tree, the status bar and terminals
each take a font and a size of their own (`tabs`, `file_tree`, `status_bar`, `terminal`), and
a theme has a color for each part of the window (tab bar, borders, status bar, popups, gutter,
git, diagnostics, the terminal's ANSI colors) that follows a general color unless it is named.
The gutter, scrolling, scroll bars, the tabs' cross and the terminal's cursor have settings of
their own, and `theme` can name a light and a dark theme that follow the system;
see [documentation/settings.md](documentation/settings.md#parts-of-the-window) and
[documentation/themes.md](documentation/themes.md#derived-colors).

[docs/settings.example.jsonc](docs/settings.example.jsonc) lists every key with its default and
its range. Settings of one feature are on its page: language servers (`lsp`,
`document_highlights`, `code_lens`, `format_on_type`), spell checking (`spell_check`), extensions (`extension_registry`), git
(`inline_blame`), large files (`large_files`: read in the background, plain, read-only), the project scan (`file_scan_exclusions`,
`file_scan_inclusions`), the review (`review`), collaboration (`collab`), the agent (`ai`,
`mcp_servers`, `agents`), edit predictions (`edit_predictions`), voice input (`voice`), data sources
(`data_sources`), local history (`local_history`) and telemetry (`telemetry`); [documentation/settings.md](documentation/settings.md#settings-described-elsewhere)
has the table.

Secrets are never written in the settings. The model key is read from the environment variable
named by `ai.api_key_env` (default `ANTHROPIC_API_KEY`), and a database password from `op://...`,
`$VARIABLE` or `~/.pgpass`. With the 1Password CLI, put the reference in a `.env.tpl`, for
example `ANTHROPIC_API_KEY=op://Company/Anthropic/api-key`, and start Wye with:

```sh
op run --env-file=.env.tpl -- build/release/wye .
```

## Layout

```
src/base       arenas, strings, arrays, hash maps, UTF-8, grapheme clusters, thread pool,
               regular expressions, fuzzy matching, JSON, SHA-256, PNG, SVG
src/platform   headless: clock, files, child processes, pty, sockets, file watching, TLS (tls.c)
               window_sdl.c: window, events, timers, clipboard, dialogs
               cocoa.m: the macOS menu bar and Trash (Objective-C)
src/text       metric tree, rope, CRDT buffer, operation codec, documents on disk, line diff,
               patch, multibuffer, search, Markdown parsing
src/language   tree-sitter (registry, syntax trees, highlighting, outline), JSON-RPC, LSP client,
               snippets, language server downloads
src/display    display map: folds, inlays, tabs, soft wrap
src/editor     selections, movement, editing commands, find and replace
src/ui         flexbox-style layout
src/workspace  project scan, .gitignore rules, settings, keymap, themes,
               project search, tasks, git
src/term       terminal core: escape sequences, cell grid, scrollback, keys
src/debug      DAP client and launch configurations
src/collab     sharing over a socket, network, encryption, relay, sessions; wye-relay, wye-host
src/net        HTTP client (plain sockets, Unix sockets, curl for HTTPS), child processes
src/ai         model providers, tools, MCP, agent loop, ACP, project rules files
src/predict    edit predictions: history, prompt, engine, models, llama-server
src/voice      voice input: WAV, speech detection, Whisper requests, spoken commands, whisper-server
src/ext        WebAssembly interpreter, extension loader
src/db         PostgreSQL protocol, connections, catalog, SQL tokenizer, data source settings
src/docker     Docker: endpoint, Engine API engine, decoders, Compose topology, graph layout
src/gfx        renderer (Metal on macOS, OpenGL elsewhere), fonts, shaping, glyph atlas
src/app        the executable
tests          unit tests (one runner, `wye_tests [filter]`), scripted stand-ins (fake_*.c)
tests/app      application tests (<area>/*.wye), their fixtures, and the scripts of the smoke targets
fuzz           fuzz targets, usable with libFuzzer or the bundled driver
queries        Wye's own tree-sitter queries (folds, indentation, outline)
extensions     the extension API (wye.h) and an example
icons          Wye's own SVG icons, embedded at build time
tools          generators (grammars, Unicode tables)
third_party    vendored tree-sitter runtime and grammars, at pinned commits
docs           the plans and one document per phase
documentation  the user documentation, one page per feature
```

Modules only depend on the ones listed before them, and everything except `src/gfx`,
`window_sdl.c` and `src/app` is headless: it is what the tests, the fuzzers, `wye-relay` and
`wye-host` link. [AGENTS.md](AGENTS.md) has the exact graph.

## Decisions taken so far

The plan lists open decisions; these were settled while building phases 0-2.

| Decision | Choice | Why |
| --- | --- | --- |
| Primary platform | macOS, kept portable to Linux | It is the development machine. CI builds and tests the headless modules on Linux too. |
| Windowing library | SDL3 | One dependency for window, input, clipboard and timers. Only `window_sdl.c` includes it. |
| Graphics API | Metal on macOS, OpenGL 3.3 core elsewhere | OpenGL is deprecated on macOS. Each backend is one file behind `src/gfx/gfx.h` (`renderer_metal.m`, `renderer.c`) and both draw the same pixels. `-DWYE_RENDERER=OPENGL` builds the OpenGL one on macOS too. |
| Build system | CMake + Ninja behind a Makefile | One command per task, and `compile_commands.json` for clangd in phase 6. |
| Text layout | Monospace cell grid | Exact cursor and wrap arithmetic, shared with the future terminal. No proportional fonts. |
| Regular expressions | Hand-written engine (`base/regex.c`) | Linear time by construction, no dependency. |
| UI | Immediate mode | Layout, drawing and hit-testing every frame from the application's own state. |
| Settings format | JSON with comments | One hand-written parser serves settings, keymap, themes, sessions and later JSON-RPC. |
