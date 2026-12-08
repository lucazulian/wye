<img src="docs/logo/05-fiume.svg" alt="Wye logo" width="96">

# Wye

A code editor written from scratch in C11, with real-time collaboration designed in from the
first line: the text buffer is a CRDT, positions are anchors, and every edit is a serializable
operation. The full plan is in [docs/PROMPT.md](docs/PROMPT.md); a second plan,
[docs/AGENTIC_PROMPT.md](docs/AGENTIC_PROMPT.md), covers what to add on top of it to reach the
agent workspace features of Delta.

Phases 0 to 6 are implemented. Today Wye is a code editor with a project workspace: completion,
diagnostics, navigation, rename and formatting from language servers (clangd and others), syntax
highlighting, folding, outline and indentation from tree-sitter (C, C++, Rust, JavaScript,
TypeScript, Python, Elixir, Erlang, Bash, JSON, YAML, TOML, Markdown),
file tree, fuzzy file finder, menus, command palette, panes and tabs, multiple cursors, find and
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
| 5 | [Syntax](docs/phase-5-syntax.md) | done; exit criterion met in part |
| 6 | [Language servers](docs/phase-6-lsp.md) | done |
| 7+ | [Plan](docs/PROMPT.md) | not started |

## Building

Needs a C11 compiler (clang or gcc), CMake 3.20+ and Ninja. The graphical application also
needs SDL3, FreeType and HarfBuzz; without them only the headless modules and tests are built.
tree-sitter and its grammars are vendored in `third_party/`.

```sh
brew install cmake ninja pkg-config sdl3 freetype harfbuzz   # macOS

make                 # build with ASan + UBSan             -> build/debug
make test            # unit tests + fuzz smoke tests under ASan/UBSan, then under TSan
make run FILE=path   # optimised build, open a file or folder -> build/release/wye
make smoke           # drive the app with scripted input under ASan + UBSan (needs a display)
make smoke-lsp       # the same for language server features, with a scripted server
make smoke-menus     # menu bar, context menus, file commands, switching project
make smoke-share     # two instances editing one file over a socket
make lsp             # check the language server client with the installed clangd
make app             # macOS: build/Wye.app, with its icon, for the Dock or /Applications
make fuzz            # every fuzz target for 30 s (FUZZ_SECONDS=...)
make converge        # the long CRDT convergence run (DURATION=seconds, default one hour)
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
always on.

## Layout

```
src/base       arenas, strings, arrays, hash maps, UTF-8, grapheme clusters, thread pool,
               regular expressions, fuzzy matching, JSON
src/platform   headless: clock, files, child processes, streams, file watching
               window_sdl.c: window, events, timers, clipboard, dialogs
               cocoa.m: the macOS menu bar and Trash (the only Objective-C file)
src/text       metric tree, rope, CRDT buffer, operation codec, documents on disk, line diff
src/language   tree-sitter (registry, syntax trees, highlighting, outline), LSP client, snippets
src/collab     one buffer shared between two processes over a socket
src/display    display map: folds, inlays, tabs, soft wrap
src/editor     selections, movement, editing commands, find and replace
src/ui         flexbox-style layout
src/workspace  project scan, .gitignore rules, settings, keymap, themes
src/term       terminal core: escape sequences, cell grid, scrollback (front end in phase 8)
src/gfx        OpenGL renderer, fonts, shaping, glyph atlas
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

Two building blocks of later phases are already in the tree, built and tested but not yet
used by the application: line diff (`src/text/diff.c`, for phase 9) and the terminal core
(`src/term/term.c`, phase 8: escape sequence parser and cell grid, no pty or drawing yet).

## Decisions taken so far

The plan lists open decisions; these were settled while building phases 0-2.

| Decision | Choice | Why |
| --- | --- | --- |
| Primary platform | macOS, kept portable to Linux | It is the development machine. CI builds and tests the headless modules on Linux too. |
| Windowing library | SDL3 | One dependency for window, input, clipboard and timers. Only `window_sdl.c` includes it. |
| Graphics API | OpenGL 3.3 core | The same shaders run on macOS and Linux. Only `src/gfx/renderer.c` talks to it, so moving to Metal later is a one-file job. |
| Build system | CMake + Ninja behind a Makefile | One command per task, and `compile_commands.json` for clangd in phase 6. |

| Text layout | Monospace cell grid | Exact cursor and wrap arithmetic, shared with the future terminal. No proportional fonts. |
| Regular expressions | Hand-written engine (`base/regex.c`) | Linear time by construction, no dependency. |

| UI | Immediate mode | Layout, drawing and hit-testing every frame from the application's own state. |
| Settings format | JSON with comments | One hand-written parser serves settings, keymap, themes, sessions and later JSON-RPC. |

No decision of the plan is still open.
