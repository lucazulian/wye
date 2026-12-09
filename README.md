<img src="docs/logo/05-fiume.svg" alt="Wye logo" width="96">

# Wye

A code editor written from scratch in C11, with real-time collaboration designed in from the
first line: the text buffer is a CRDT, positions are anchors, and every edit is a serializable
operation. The full plan is in [docs/PROMPT.md](docs/PROMPT.md); a second plan,
[docs/AGENTIC_PROMPT.md](docs/AGENTIC_PROMPT.md), covers what to add on top of it to reach the
agent workspace features of Delta.

Phases 0 to 9 are implemented. Today Wye is a code editor with a project workspace: completion,
diagnostics, navigation, rename and formatting from language servers (which Wye downloads by itself), syntax
highlighting, folding, outline (panel, breadcrumbs, sticky lines) and indentation from tree-sitter (C, C++, Rust, JavaScript,
TypeScript, Python, Elixir, Erlang, Go, Zig, Ruby, R, Lua,
Clojure, Gleam, Roc, Haskell, OCaml, Lean, Bash, CSS, Dockerfile, Makefile, JSON, YAML, TOML, Markdown, LaTeX, SQL, tree-sitter queries),
file tree (move, copy, duplicate, drag and drop), fuzzy file finder, project search and replace in one editable tab, a terminal, tasks, git, image, Markdown and SVG previews, PostgreSQL data sources (a Database panel, table grids, SQL consoles), menus, command palette, panes and tabs that can be dragged and pinned, multiple cursors, find and
replace, settings, keymap and themes in files. The buffer underneath is already the
collaborative one.

| Phase | Document | State |
| --- | --- | --- |
| 0 | [Foundations](docs/phase-0-foundations.md) | done |
| 1 | [CRDT buffer](docs/phase-1-crdt-buffer.md) | done |
| 2 | [Rendering](docs/phase-2-rendering.md) | done |
| 3 | [Editor view](docs/phase-3-editor-view.md) | done, needs hands-on use |
| 4 | [UI and workspace](docs/phase-4-ui-workspace.md) | done, needs a week of real use |
| 4+ | [Early collaboration test](docs/early-collaboration.md) | done |
| 5 | [Syntax](docs/phase-5-syntax.md) | done |
| 6 | [Language servers](docs/phase-6-lsp.md) | done |
| 7 | [Project search and multibuffer](docs/phase-7-multibuffer.md) | done |
| 8 | [Terminal and tasks](docs/phase-8-terminal.md) | done, needs hands-on use |
| 9 | [Git](docs/phase-9-git.md) | done; Wye's own commits still to be made with it |
| 12a | [Edit predictions](docs/phase-12a-edit-predictions.md) | built and tested with a scripted model; not yet run with a real one |
| G1-G4 | [Review](docs/phase-g1-g4-review.md) | built; checked on a temporary repository, not yet on a real 32-file branch |
| 14 | [Data sources](docs/phase-14-data-sources.md) | built; checked against a scripted server and PostgreSQL 18.6, not yet with 1Password |
| 10+ | [Plan](docs/PROMPT.md) | not started |

## Building

Needs a C11 compiler (clang or gcc), CMake 3.20+, Ninja and OpenSSL 3, used for TLS only. The
graphical application also needs SDL3, FreeType and HarfBuzz; without them only the headless
modules and tests are built. Working on Wye also needs `clang-format`, which formats every
change. tree-sitter and its grammars are vendored in `third_party/`. On
macOS the build takes Homebrew's `openssl@3` even when a newer `openssl` is linked; set
`OPENSSL_ROOT_DIR` to use another.

```sh
brew install cmake ninja pkg-config openssl@3 sdl3 freetype harfbuzz clang-format  # macOS
sudo apt-get install cmake ninja-build libssl-dev clang-format                      # Debian, Ubuntu
sudo dnf install cmake ninja-build openssl-devel clang-tools-extra                  # Fedora

make                 # build with ASan + UBSan             -> build/debug
make test            # unit tests + fuzz smoke tests under ASan/UBSan, then under TSan
make run FILE=path   # optimised build, open a file or folder -> build/release/wye
make smoke           # drive the app with scripted input under ASan + UBSan (needs a display)
make smoke-lsp       # the same for language server features, with a scripted server
make smoke-menus     # menu bar, context menus, file commands, switching project
make smoke-preview   # the image viewer, the Markdown preview and the SVG preview
make smoke-search    # a replacement across 20 files, reviewed in one tab
make smoke-terminal  # a shell, vi and a task
make smoke-git       # staging, commits and branches on a temporary repository
make smoke-review    # a branch reviewed: files marked, a comment, the guide, an edit through it
make smoke-share     # two instances editing one file over a socket
make smoke-predict   # edit predictions, with a scripted model in place of llama-server
make smoke-db        # the Database panel, a table and a SQL console, against a scripted server
make pg              # data sources against a real PostgreSQL started for the run (initdb on the PATH)
make predict         # edit predictions against a real model (downloads 1.5 GB; MODEL=zeta-2.1: 5.1 GB)
make lsp             # check the language server client with the installed clangd
make servers         # download every language server Wye knows and try it
make app             # macOS: build/Wye.app, with its icon, for the Dock or /Applications
make fuzz            # every fuzz target for 30 s (FUZZ_SECONDS=...)
make converge        # the long CRDT convergence run (DURATION=seconds, default one hour)
make format-check    # lines changed since main (BASE=...) must be clang-formatted, as in CI
```

## Using the editor

```sh
build/release/wye .                             # open a folder as a project
build/release/wye src/text/buffer.c             # open one file
build/release/wye --demo-peer file              # a simulated second replica types along
build/release/wye --host /tmp/s file            # share a file with a second wye (--join /tmp/s)
build/release/wye --bench 10 big-file.c         # auto-scroll, print frame statistics
build/release/wye --hidden --script s.txt .     # feed scripted input (for checks)
```

Cmd+P finds a file, Cmd+Shift+P lists every command. The keys are in
[docs/phase-4-ui-workspace.md](docs/phase-4-ui-workspace.md#using-it) and
[docs/phase-3-editor-view.md](docs/phase-3-editor-view.md#default-keys). Settings live in
`~/.config/wye/settings.json` (Cmd+, opens it). The frame-time meter in the status bar is
always on, next to Wye's own CPU and memory use, each with a 30-second graph. For screencasts, `"keystrokes": true` shows the keys being pressed, as KeyCastr
does (View > Toggle Keystrokes, Ctrl+Alt+Cmd+K). `remove_trailing_whitespace_on_save` and
`ensure_final_newline_on_save` clean files up when they are saved. Data sources are named in
`"data_sources"` (see [docs/phase-14-data-sources.md](docs/phase-14-data-sources.md#settings)):
a password is never written there, only where it is (`op://...`, `$VARIABLE`, or `~/.pgpass`),
and Wye asks for it otherwise. Git > Review Changes, or `review-open:main` in the palette,
reviews a change file by file or in steps, with comments; its settings are the `"review"`
object (see [docs/phase-g1-g4-review.md](docs/phase-g1-g4-review.md)).

## Layout

```
src/base       arenas, strings, arrays, hash maps, UTF-8, grapheme clusters, thread pool,
               regular expressions, fuzzy matching, JSON
src/platform   headless: clock, files, child processes, streams, file watching, TLS (tls.c)
               window_sdl.c: window, events, timers, clipboard, dialogs
               cocoa.m: the macOS menu bar and Trash (Objective-C)
src/text       metric tree, rope, CRDT buffer, operation codec, documents on disk, line diff,
               multibuffer, search
src/language   tree-sitter (registry, syntax trees, highlighting, outline), LSP client, snippets
src/collab     one buffer shared between two processes over a socket
src/display    display map: folds, inlays, tabs, soft wrap
src/editor     selections, movement, editing commands, find and replace
src/ui         flexbox-style layout
src/workspace  project scan, .gitignore rules, settings, keymap, themes,
               project search, tasks, git
src/term       terminal core: escape sequences, cell grid, scrollback, keys
src/db         PostgreSQL protocol, connections, catalog, SQL tokenizer, data source settings
src/gfx        renderer (Metal on macOS, OpenGL elsewhere), fonts, shaping, glyph atlas
src/app        the executable
tests          unit tests (one runner, `wye_tests [filter]`)
fuzz           fuzz targets, usable with libFuzzer or the bundled driver
tools          generators (Unicode tables)
queries        Wye's own tree-sitter queries (folds, indentation, outline)
third_party    vendored tree-sitter runtime and grammars, at pinned commits
docs           the plan and one document per phase
```

Modules only depend on the ones listed before them, and `base`, `platform/os`, `text`,
`language`, `display` and `editor` never link graphics: they are what the tests, the fuzzers and one day
the collaboration server use.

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
