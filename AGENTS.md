# AGENTS.md

Instructions for coding agents working on Wye, and for anyone changing its code. Start from
[README.md](README.md) for what Wye is and how to build it; this file is the operational
version: the commands, the layout, the rules and the recipes.

## What Wye is

A code editor written from scratch in C11, with real-time collaboration designed in from the
first line: the text buffer is a CRDT, positions are anchors, every edit is a serializable
operation. One executable (`wye`), plus three headless ones (`wye-relay`, `wye-host`, `wye-gdb`).

- [documentation/](documentation/README.md) has one page per feature: what it does, its keys,
  menus and settings, and under "Limits" what it does not do. Read the page of the area you are
  about to touch.
- The README's "State" table says what each part has been checked with: some features are
  complete, others are built and tested only against a scripted counterpart. Do not present
  one of the second kind as finished.
- Do not assume something exists because a page or a comment names it as future work. The
  README's table and its Layout section may also lag behind the tree. When they disagree with
  the code, the code and `CMakeLists.txt` are right.

## Software Philosophy

Simplicity is the primary design constraint. Code is read far more often than it is written:
optimize for the next person who has to understand, change, or delete it.

### Simplicity first

- Choose the simplest solution that fully solves the problem. Do not add abstractions, layers,
  configuration options, or extension points for needs that do not exist yet.
- Never build on top of complexity. If the code you need to touch is too complex to change
  safely, do not work around it and do not add another special case. Either:
  1. refactor it first, preserving behavior exactly, in a separate step from the functional
     change; or
  2. stop and ask, if the refactor is large, risky, or outside the scope of the task.
- Treat growing complexity as a signal that the design is wrong, not as a cost to absorb. Deep
  nesting, long functions, flag parameters, and scattered special cases all mean: step back
  and simplify.
- Prefer deleting code to adding it. The best change is often the one that removes a concept.
- Prefer boring, explicit code over clever code. Avoid indirection, metaprogramming, and
  implicit behavior unless they clearly pay for themselves.

### Changing features

- Before modifying a feature, understand the full flow end to end: who triggers it, what data
  moves through it, and what the outcome should be.
- Design the change around the flow as it should be: streamlined and coherent from the user's
  and the system's point of view. Do not bolt a patch onto the existing path if the result is
  a flow that no one would design on purpose.
- If the request, implemented literally, would produce an awkward, redundant, or inconsistent
  flow, say so and propose a better one before writing code.
- When a change makes existing steps, branches, or code paths obsolete, remove them. Do not
  leave dead paths, unused parameters, or compatibility shims without a stated reason.
- If requirements are ambiguous or contradict the existing behavior, ask. Do not guess and
  encode the guess.

### Readability

- Names carry the design. Use precise, intention-revealing names from the domain; rename when
  the meaning changes.
- Keep functions and modules small and focused on one responsibility, at one level of
  abstraction.
- Make control flow obvious: early returns over nested conditionals, explicit data flow over
  hidden state, no surprising side effects.
- Comments explain why, not what. If a comment is needed to explain what the code does,
  simplify the code instead.
- Follow the conventions already present in the codebase. Consistency beats personal
  preference.

### Maintainability

- Keep changes small, focused, and reviewable. Never mix refactoring and behavior changes in
  the same step.
- Avoid duplication of knowledge, but do not abstract prematurely: tolerate a little
  repetition until the common shape is clear.
- Minimize coupling. Depend on narrow, explicit interfaces; keep state and side effects at the
  edges; keep core logic pure where practical.
- Make invalid states hard to represent. Validate at the boundaries, then trust the data
  inside.
- Handle errors explicitly and close to where they can be acted on. Never swallow errors
  silently, and never add fallbacks that hide a real failure.
- Add a dependency only when it clearly outweighs the cost of owning it.

### Correctness and verification

- Behavior-preserving refactors must be proven as such: existing tests pass unchanged. If
  there are no tests covering the code, add them before refactoring.
- Test behavior, not implementation details. Tests should survive a refactor.
- Measure before optimizing for performance. Do not trade clarity for speed without evidence
  that it matters.
- Leave the code you touch a little better than you found it, within the scope of the task.

### When in doubt

Stop and ask rather than proceeding when:

- the simplest correct solution requires changing more than the task asked for;
- a necessary refactor is larger than the change itself;
- the requested behavior conflicts with a sensible flow or with existing behavior;
- you are about to add complexity that you cannot justify in one sentence.

## Commands

Everything goes through the Makefile, a thin wrapper around CMake presets.

| Command | What it does |
| --- | --- |
| `make` | Debug build with ASan + UBSan in `build/debug`; refreshes `compile_commands.json` |
| `make test` | Unit tests + 3-second fuzz smoke tests under ASan/UBSan, then again under TSan |
| `make werror` | The debug build with `-Werror`, as CI, in `build/werror` (`WERROR=ON` only reaches a build folder when it is first configured) |
| `make check` | `format-check`, `werror`, `test`, `app-test` and every `smoke-*`, in turn, stopping at the first failure. Needs a display |
| `build/debug/wye_tests [filter]` | Only the tests whose name contains `filter` (fastest loop) |
| `make app-test` | The application tests `tests/app/<area>/*.wye`, in parallel, under ASan/UBSan; `TESTS="undo find"` filters, `TAGS=slow`, `JOBS=n`, `ALL=1`. Needs a display |
| `make screenshots` | macOS: the README's pictures of the review, of agent threads, of a plan to review, of delegated threads, of an agent followed, of a conversation searched, of Mermaid diagrams, of a notebook, of Python, of a value viewed as a table, of a spreadsheet, of the Settings tab, of an update's card, of the list of themes, of the list of key bindings, of the Containers tab, of the Podman tab, of the Kubernetes tab, of Vim mode, of the keyboard on a control with Accessibility Help, of a 3D model, of a circuit board, of the debugger, of the HTTP client, of a merge conflict, of the blame column, of a change opened in place, of the list of projects, of code coverage, of the icon in the menu bar and of the About panel again, from `tests/app/screenshots/*.wye` (tagged `screenshot`, so `make app-test` skips them) into `documentation/screenshots/review-*.png`, `agent-threads*.png`, `agent-plan.png`, `agent-delegate.png`, `agent-follow.png`, `agent-find.png`, `markdown-preview.png`, `mermaid.png`, `notebook.png`, `python.png`, `data-table.png`, `spreadsheet.png`, `settings-editor.png`, `update.png`, `theme-picker.png`, `key-bindings.png`, `containers.png`, `podman.png`, `kubernetes.png`, `modal-editing.png`, `accessibility.png`, `3d-model.png`, `3d-model-text.png`, `circuit-board.png`, `circuit-board-text.png`, `debugger.png`, `http-client.png`, `merge-conflict.png`, `blame.png`, `opened-change.png`, `project-list.png`, `coverage.png`, `menu-bar-icon.png` and `about.png`; then `editor.png`, `search.png`, `preview.png`, `project-statistics.png`, `hex-editor.png`, `compare.png` and `git.png` from `tests/app/readme/*.wye`, on a copy of Wye's sources in `build/readme-shots`, and from `tests/app/pictures.sh` those that need a program beside Wye: `language-servers.png`, `terminal.png`, `data-sources.png`, `edit-predictions.png`, `edit-prediction-lines.png`, `embedded.png`, `collaboration.png`, `remote-development.png`, `voice-input.png`, `recording.png`, and `agent-browser.png` with an installed Chrome, Chromium, Edge or Brave |
| `cmake --build build/debug --target wye_tests` | Build one target |
| `make fuzz` | Every fuzz target for `FUZZ_SECONDS` (default 30) on `build/sanopt` |
| `make converge DURATION=3600` | The long CRDT convergence run, 5 replicas |
| `make properties PROP_SCALE=20` | Every property test with 20 times its cases, on `build/sanopt` |
| `make mutate SRC=file.c FILTER=words` | Mutation testing of one file with `wye_tests FILTER` (`tools/mutate.py`, Python 3) |
| `make coverage` | Which lines the tests run, on `build/coverage` (clang's coverage, no sanitizers): unit tests, then application tests and smoke targets where there is a display; `build/coverage/report.txt` per file, `build/coverage/html` per line, `build/coverage/lcov.info` for Wye's own gutter. `COVERAGE_SMOKES="smoke-db"` narrows the smoke targets |
| `make release` / `make run FILE=path` | Optimised build without sanitizers, `build/release/wye` |
| `make bench` | Frame times while a file is scrolled and typed in, a file of 100,000 lines, start-up and memory, on the release build with a hidden window; `BENCH_SECONDS=5`; the report is `build/bench/report.txt`. Needs a display |
| `make app` | macOS: `build/Wye.app` |
| `make format` | `clang-format -i` on every `.c`/`.h` under `src`, `tests`, `fuzz`; rewrites the whole tree, so only when asked (see C conventions) |
| `make format-check BASE=main` | Fails if lines changed since `BASE` (uncommitted included) are not clang-formatted; CI runs it |
| `make clean` | Removes the whole `build/` folder and `compile_commands.json` |

Smoke checks, each driving the real editor hidden, with a scripted input file from
`tests/app/` and a throwaway project and configuration folder under `build/`:

| Command | Covers |
| --- | --- |
| `make smoke` | A tour of the editor and workspace features |
| `make smoke-lsp` | Language server features, against `tests/fake_lsp.c` |
| `make smoke-menus` | Menu bar, context menus, file commands, switching project |
| `make smoke-preview` | Image viewer and Markdown preview |
| `make smoke-windows` | Two windows on one project: a shared edit and one language server, a tab moved, `wye PATH` from a second command reaching the running process, a restart (`tests/app/windows.sh`) |
| `make smoke-hot-exit` | Hot exit with real processes: Wye killed with unsaved changes in a file and an untitled tab, both back at the next start, again after a quit that asks nothing, gone once saved and closed (`tests/app/hot_exit.sh`) |
| `make smoke-keycast` | Keystrokes overlay: keys shown, toggled from action, key and menu, faded, its settings |
| `make smoke-a11y` | The panels toured with the tree a screen reader is given: nothing that can be pressed or focused without a name |
| `make smoke-search` | Replace across 20 files in one multibuffer |
| `make smoke-terminal` | A shell, vi, find in the output, a task, and a task whose coverage report is read |
| `make smoke-tests` | Go tests run from the gutter's ▶: a failure and its excerpt, the failures again, the results list, a run with coverage and its marks (needs `go`) |
| `make smoke-git` | Staging, commits, branches on a temporary repository |
| `make smoke-review` | A branch reviewed against `main`: files marked, a comment, the guide, an edit |
| `make smoke-compare` | `wye --diff` on two files: both layouts, an edit saved, the patch copied |
| `make smoke-share` | Two instances editing one file over a Unix socket |
| `make smoke-debug` | Breakpoints, stepping, variables, against `tests/fake_dap.c` |
| `make smoke-gdb` | A board debugged through gdb: the gdb server started, the program written, a breakpoint, registers, peripherals, a pause, against `tests/fake_gdb.c` behind the real `wye-gdb` |
| `make smoke-device` | A board on USB: the serial monitor and a task that flashes a UF2 file and reopens the monitor, against `tests/fake_board.c` |
| `make smoke-notebook` | A notebook run in a kernel: cells, an error, a line asked for, an interrupt, a picture, a restart, the file saved, against `tests/fake_kernel.c` |
| `make smoke-collab` | Relay + host + guest, with the relay hanging up four times |
| `make smoke-remote` | Open Remote Project over a scripted ssh and in a scripted container, against `tests/fake_remote.c` and the real `wye-host --stdio` |
| `make smoke-agent` | A scripted model proposes a multi-file change, against `tests/fake_model.c` |
| `make smoke-control` | A shell script (`tests/app/control.sh`) drives a running Wye with `wye ctl`: a thread in a worktree, waited for, its diff |
| `make smoke-browser` | An agent's browser, against `tests/fake_browser.c`: a site asked about, a page read, clicked and typed into with `wye ctl browser` (`tests/app/browser.sh`), a picture, a video read back by `record_check`, the tools through `wye ctl mcp`, a denied site refused |
| `make smoke-predict` | Edit predictions from a scripted local model, started as `llama-server` |
| `make smoke-voice` | Dictation and spoken commands, against `tests/fake_whisper.c` started as `whisper-server`, with a WAV file for the microphone |
| `make smoke-record` | Screen recording with the system's encoder: the window with a WAV file as sound and a pause, a tab; both videos read back by `record_check`, and 10 minutes encoded in step |
| `make smoke-ext` | An extension brings a language, a theme and commands |
| `make smoke-db` | Database panel, table grid, SQL console and its safety rules, query plans and their comparison, against `tests/fake_pg.c`; then a source of each other engine: SQLite in the real `sqlite3`, MySQL and SQL Server against `tests/fake_mysql.c` and `tests/fake_mssql.c` |
| `make smoke-containers` | Containers tab: graph of 34 containers, a stop from the context menu, detail, logs, a removal declined, against `tests/fake_docker.c` |
| `make smoke-kube` | Kubernetes tab: graph by namespace, a change from a watch, detail and pods, logs and describe in a terminal, another context, against `tests/fake_kube.c` as `kubectl` |

Checks that need something outside the repository:

| Command | Needs |
| --- | --- |
| `make lsp` | `clangd`; runs the client on Wye's own sources |
| `make dap` | `lldb-dap` (Xcode, or LLVM 18+) |
| `make predict MODEL=sweep-1.5b` | Network; downloads `llama-server` and the model into `build/predict` (1.5 or 5.1 GB) and runs the cases of `tests/data/predict/cases` |
| `make servers` | Network; downloads every language server into `build/servers` (about 600 MB) |
| `make collab-soak DURATION=600` | Nothing; five processes typing at each other |
| `make pg` | `initdb`, `pg_ctl` and `postgres` on the PATH; a throwaway cluster in `build/pg/cluster`, about 70 s |
| `make sqlite` | `sqlite3` 3.37 or later on the PATH (macOS has it); a database made in `build/sqlite`. Runs `sqlite_check`: the catalog, table pages, values, an atomic rollback, a cancel and read-only and safe mode, through the real program |
| `make jupyter` | An interpreter that has `ipykernel`, named by `JUPYTER_PYTHON`; without it, `python3` and the network, to make one in `build/jupyter/venv`. Runs `jupyter_check`: the kernel client against the real kernel, and tables of NumPy, pandas and polars values where they are installed |
| `make browser` | Chrome, Chromium, Edge or Brave installed (`BROWSER=program` names one); runs `browser_check`: the agent's browser against the real one, on pages of `tests/data/browser/site` served on this machine |
| `make docker` | Docker running and the `docker` program; brings up the throwaway Compose project `wye-docker-check` (`tests/docker/compose.yml`), checks it with `docker_check`, takes it down |
| `make ci-linux` | Docker running; the Linux jobs of CI in a container of Ubuntu 24.04 (`packaging/ci/Dockerfile`): `make test` with clang and `-Werror`, then with gcc, each in `build/ci-linux/<compiler>`. `CI_CC=gcc` runs one; `make ci-linux-shell` opens a shell there |

Presets (`CMakePresets.json`): `debug` (ASan+UBSan), `tsan` (headless), `sanopt` (optimised +
ASan+UBSan, headless), `release`, `fuzz` (libFuzzer, needs upstream clang, not Apple clang),
`coverage` (clang's coverage instrumentation, no sanitizers).
Options: `WYE_SANITIZE`, `WYE_WERROR`, `WYE_LIBFUZZER`, `WYE_COVERAGE`, `WYE_APP`
(`AUTO`/`ON`/`OFF`),
`WYE_RENDERER` (`AUTO`/`METAL`/`OPENGL`; `AUTO` is Metal on macOS and OpenGL elsewhere).
`make ... WERROR=ON` turns warnings into errors, as CI does, in a build folder configured
for the first time; `make werror` keeps such a build in `build/werror`.

Dependencies: a C11 compiler, CMake 3.20+, Ninja and OpenSSL 3 (`libssl-dev` or
`openssl-devel` on Linux; on macOS Homebrew's `openssl@3`, which CMake takes even when a newer
`openssl` is linked, unless `OPENSSL_ROOT_DIR` names another). The graphical application also
needs SDL3, FreeType, HarfBuzz and, except on macOS, where it draws with Metal, OpenGL
(`brew install cmake ninja pkg-config openssl@3 sdl3 freetype harfbuzz`); without them only the
headless modules and tests are built, silently. tree-sitter and the grammars are vendored.
`clang-format` is required to work on Wye: it is not needed to build, but every change is
formatted with it (`brew install clang-format`; `clang-format` on Debian and Ubuntu,
`clang-tools-extra` on Fedora).

### Before starting a feature

1. Look at what earlier work left: `git worktree list`, `du -sh build .claude/worktrees/*/build`,
   `ls -d /tmp/wye-*` and `df -h .`.
2. Remove what is no longer used, by the rules of "Leave as little on disk as possible" under
   Git and CI. What holds work found nowhere else is not removed: say what it is and ask.
3. Keep everything the feature needs outside the tree (logs, copies, scripts, pictures,
   configuration folders) in one folder, `/tmp/wye-<feature>/`, so that the end of the feature
   has one folder to remove. Do not write loose files in `/tmp`.

### What to run before calling a change done

1. The changed lines formatted with `clang-format`: `make format-check` passes (see C
   conventions). CI fails otherwise.
2. `make` with no new warnings. CI builds with `-Werror` (clang on Linux and macOS), so a
   warning is a failure there: check with `make werror` (`make WERROR=ON` does not change a
   build folder that is already configured). A change to a headless module also builds on
   Linux with clang and gcc: `make ci-linux` where Docker runs.
3. `build/debug/wye_tests <filter>` while iterating, then `make test` (both sanitizer builds).
4. `make app-test` and the `make smoke-*` target of the area you touched, if you touched
   `src/app` or something it shows; a behaviour a person can see gets a test in `tests/app/`. These need a window server (macOS desktop session); they cannot run on a headless
   Linux box.
5. For parsers and decoders of untrusted input: the matching fuzz target for at least 30 s,
   for example `cmake --build build/sanopt --target fuzz_json && build/sanopt/fuzz_json --seconds 30`
   (`make sanopt` first if `build/sanopt` does not exist).
6. For anything in `src/text/buffer.c`, `op_codec.c` or `src/collab`: `make converge DURATION=60`
   at the very least.
7. For `src/db`: `make smoke-db`, the fuzz targets of the drivers you touched (`fuzz_pg`,
   `fuzz_mysql`, `fuzz_tds`, `fuzz_sqlite`, `fuzz_sql`), and `make pg` when a PostgreSQL is
   installed, `make sqlite` when sqlite3 is.
   For `src/docker`: `make smoke-containers`, `build/sanopt/fuzz_docker --seconds 60`, and
   `make docker` when Docker is running.
   For `src/a11y`, `src/app/a11y.c` or `src/platform/accessibility*`:
   `build/sanopt/fuzz_a11y --seconds 60`, `make app-test TESTS=accessibility/` and
   `make smoke-a11y`; for `dbus.c`, `atspi.c` or `atspi_bridge.c` also
   `build/sanopt/fuzz_dbus --seconds 60`, `build/debug/wye_tests atspi` and `dbus` (the runner takes one filter), and
   `make ci-linux`, where they are what Orca would talk to.
   For `src/workspace/coverage.c` or `src/app/coverage.c`:
   `build/sanopt/fuzz_coverage --seconds 60`, `build/debug/wye_tests coverage`,
   `make app-test TESTS=coverage/`, `make smoke-tests` and `make smoke-terminal`.
   For `src/workspace/storage.c` or `src/app/cleanup.c`: `build/debug/wye_tests storage_` and
   `make app-test TESTS="storage/ panels/about"`.
   For `src/kube` or `src/app/kube.c`: `make smoke-kube`, `make app-test TESTS=kubernetes/`
   and `build/sanopt/fuzz_kube --seconds 60`.
   For `src/voice` or `src/app/voice.c`: `make smoke-voice` and `fuzz_voice`.
   For `src/browser`, `src/ai/web.c`, `src/app/agent_web.c`, `src/app/agent_browser.c` or
   `src/app/control_mcp.c`: `fuzz_site_rules`, `fuzz_search`, `fuzz_cdp` and `fuzz_snapshot`,
   `build/debug/wye_tests browser_`, `web_`, `site_`, `cdp_` and `snapshot_`,
   `make app-test TESTS=browser/`, `make smoke-browser`, and `make browser` where a
   Chromium-family browser is installed.
   For `src/record`, `src/platform/record*`, `src/app/record.c` or `src/app/mic.c`:
   `make smoke-record`, `make app-test TESTS=record/`, and `make smoke-voice` (the microphone
   is shared).
   For `src/text/encoding.c`, `document.c` or `src/app/encoding.c`:
   `build/sanopt/fuzz_encoding --seconds 60` and `make app-test TESTS=encodings/`.
   For `src/pcb` or `src/app/pcb_view.c`: `build/sanopt/fuzz_pcb --seconds 60` and
   `make app-test TESTS=pcb/`.
   For `src/mesh` or `src/app/mesh_view.c`: `build/sanopt/fuzz_mesh --seconds 60` and
   `make app-test TESTS=stl/`.
   For `src/device`, `src/platform/serial.c` or `src/app/device.c`: `make smoke-device` and
   `fuzz_uf2`. For the gdb adapter, `src/debug/gdbmi.c` or `svd.c`: `make smoke-gdb`,
   `fuzz_gdbmi` and `fuzz_svd`.
   For `src/workspace/python_env.c`, `python_packages.c`, `src/language/cells.c` or
   `src/app/python.c`: `fuzz_python_env`, `fuzz_pip_list` and `make app-test TESTS=python/`.
   For `src/language/python_*.c`, `src/workspace/user_snippets.c` or `src/app/refactor.c`:
   `fuzz_python_code`, `build/debug/wye_tests _prop_` and `make app-test TESTS="refactoring/ snippets/"`.
   For `src/text/notebook.c`, `src/net/zmtp.c`, `src/net/jupyter.c`, `src/app/notebook*.c`,
   `src/app/data_view.c` or `src/workspace/python_data.c`: `fuzz_notebook`, `fuzz_zmtp`,
   `fuzz_jupyter_msg`, `fuzz_python_data`, `make smoke-notebook`,
   `make app-test TESTS="notebook/ debugger/"`, and `make jupyter` where ipykernel is
   installed.
   For `src/net/update.c` or `src/app/update.c`: `fuzz_update` and
   `make app-test TESTS=updates/`.
   For `src/base/inflate.c`, `zip.c`, `csv.c` or `src/office`: `fuzz_zip`, `fuzz_office`,
   `fuzz_import`, `build/debug/wye_tests zip`, `office`, `csv`, `import` and `png`, and
   `make app-test TESTS="agent/ spreadsheets/"`.
8. The feature's file in `documentation/` says what the code now does (see Documentation).
   A change to what the interface looks like also takes the pictures again: `make screenshots`
   (see Documentation).
9. Property tests and a mutation run for the code you changed (see "Every feature is covered"
   under Tests): `build/debug/wye_tests _prop_` for its properties, and
   `make mutate SRC=<changed .c> FILTER=<area>` (narrowed with `MUTATE_ARGS="--diff main"`
   for a small change), with every survivor either given a test or marked `mutate: ignore`
   with the reason. Report the score and the survivors you left.
10. Nothing left on disk that the work no longer needs (see "Leave as little on disk as
    possible" under Git and CI): build folders, worktrees, logs, pictures and helpers made
    along the way are removed once their results are read.

Report what you ran and what you could not run. A smoke target that was skipped because there
is no display is a fact to state, not to hide.

## Layout

```
src/base       arenas, strings, arrays, hash maps, UTF-8, graphemes, thread pool, regex,
               fuzzy matching, JSON, SHA-256, PNG, SVG, a small XML reader (xml.c), the colors
               written in a stylesheet (css_color.c), DEFLATE (inflate.c), ZIP archives (zip.c),
               CSV records (csv.c)
src/platform   os.c files/clock, process.c, pty.c, socket.c, watch.c, channel.c, serial.c
               (serial ports) (headless),
               command.c (an agent's command, in the sandbox: sandbox-exec, Landlock)
               tls.c: the only file that includes OpenSSL
               window_sdl.c: the only file that includes SDL
               cocoa.m: Objective-C (macOS menu bar, Trash)
               accessibility.h: what a screen reader is given and asks; accessibility_cocoa.m
               (Objective-C, NSAccessibility) on macOS, accessibility_atspi.c elsewhere (the
               glue to a11y/atspi_bridge.h)
               record_avf.m: Objective-C, the system's video encoder (AVFoundation); record.c
               is the same interface where there is none
src/telemetry  what the editor measures about itself: latencies, counts and gauges kept in
               memory, an event log, hangs and crash reports (telemetry.c, diagnostics.c), who
               used the processor (cpu.c) and the memory (memory.c). Nothing leaves the machine
src/text       metric tree, rope, CRDT buffer, operation codec, documents, the encodings
               files are read and written in (encoding.c), diff, patch,
               three-way merge (merge3.c), multibuffer, search, the find bar's search of rows a
               view wrapped (shown_find.c), Markdown parsing, formulas as
               text (md_math.c), Mermaid diagrams read and laid out as pictures (mermaid*.c), Jupyter
               notebooks read and edited as JSON text (notebook.c), a file's bytes edited one at
               a time, with their undo (hex.c)
src/language   tree-sitter registry and syntax, JSON-RPC, LSP client, snippets,
               language server download (install.c), code cells such as `# %%` (cells.c),
               Wye's own Python analysis: names and scopes (python_syntax.c), inspections
               (python_inspect.c), refactorings (python_refactor.c), postfix templates
               (python_postfix.c)
src/display    display map: folds, inlays, tabs, soft wrap; the arithmetic of indent guides
               and of the minimap
src/editor     selections, movement, editing commands, find and replace, Vim's and Helix's
               modes (modal.c; the grammars in modal_vim.c, modal_helix.c, the command line
               in modal_ex.c, text objects in modal_text.c)
src/ui         flexbox-style layout
src/workspace  project scan, .gitignore rules, settings, keymap, themes, project search,
               tasks, git, a git worktree per agent thread (worktree.c), the list of an
               interactive rebase (rebase.c), what a review keeps (review.c), what the
               folders of a project weigh on disk (disk_usage.c), what their files are
               made of: languages, lines of code, comments (code_stats.c), the files Wye keeps
               and can do without, measured and removed (storage.c), which Python a
               project uses (python_env.c), the packages of its environment and the
               commands that change it (python_packages.c), the code that reads a Python
               value as a table and its answer (python_data.c), the windows of the process
               and the projects they are on, where a path opens, the session's list of
               windows (windows.c), the texts of unsaved files kept for the next start
               (hot_exit.c), a macro's steps and its file (macro.c), the bookmarks of a project
               and their file (bookmarks.c), the Jest or Vitest a package.json names and the
               command that runs it (js_test.c), what test runners report (test_results.c),
               coverage reports read, added up, found in the project and kept on their
               lines (coverage.c)
src/term       terminal core: escape sequences, cell grid, scrollback, keys
src/a11y       what a window says of itself to a screen reader: the tree of roles, labels,
               states and actions, its comparison with the last one as events, the queries on
               a text, the requests checked before they are carried out (a11y.c); for Linux,
               the D-Bus wire format (dbus.c), the trees as AT-SPI objects, their answers and
               signals (atspi.c), the thread that holds the connection (atspi_bridge.c); the
               sounds of what a line has, as samples (sounds.c)
src/debug      DAP client and launch configurations; for boards behind a probe, the adapter
               that drives gdb (gdb_adapter.c; gdb_main.c -> wye-gdb), gdb's records (gdbmi.c)
               and chip descriptions, CMSIS-SVD (svd.c)
src/device     boards on USB: UF2 files and bootloader drives (uf2.c), the flash (flash.c)
src/collab     share.c (one buffer over a socket), net, crypto, relay, session, hosting;
               relay_main.c -> wye-relay, host_main.c -> wye-host,
               remote.c: remote projects over ssh and docker exec
src/net        HTTP client (http.c), child processes with pipes (spawn.c), a small HTTP
               server on 127.0.0.1 for pages the browser opens (http_serve.c), OAuth sign-ins
               (oauth.c),
               the control socket's protocol and client (control.c),
               request files .http/.rest (http_file.c),
               the hosting services' API: pull requests, threads, checks (hosting.c, and
               hosting_github.c, hosting_gitlab.c, hosting_bitbucket.c),
               ZMTP 3.0 framing (zmtp.c) and the Jupyter kernel protocol (jupyter.c),
               what a second `wye` hands to the one that runs (instance.c),
               whether a newer Wye exists: releases and commits asked and read (update.c)
src/ai         model providers, tools, MCP, agent loop, ACP, Gemini (gemini.c), pictures from
               a description (image_gen.c), MCP at an address (mcp_http.c) and the views of
               MCP Apps served to the browser (mcp_apps.c),
               threads kept on disk (thread_file.c) and their messages searched
               (thread_search.c), what following an agent through the
               files needs (follow.c), the plan written in plan mode for review (agent_plan.c)
src/browser    the agent on the web: which sites it may reach (site_rules.c), search services
               and their answers (search.c), the Chrome DevTools Protocol on a pipe (cdp.c), a
               page as a numbered outline (snapshot.c), a thread's browser and what its tools
               do (browser.c), its screencast written as a video (capture.c)
src/office     documents and archives made into Markdown for the agent (office.c; Office Open
               XML in office_ooxml.c, OpenDocument in office_odf.c, Office 97-2003 and RTF in
               office_legacy.c; HTML as text in html_text.c), and workbooks and CSV files read
               as sheets of cells for the spreadsheet tab (sheet.c)
src/ext        WebAssembly interpreter, extension loader
src/predict    edit predictions: history, prompt, engine, models, llama-server
src/voice      voice input: settings and models, WAV and the speech listener, transcription
               requests, spoken commands and dictation, whisper-server
src/record     screen recording: the clock that places frames and sound (record.c), frames
               fitted and the pointer drawn, the encoder's thread (writer.c), ffmpeg fed a
               Matroska stream (ffmpeg.c, mkv.c)
src/db         the protocols of PostgreSQL (pg.c), MySQL (mysql.c) and SQL Server (tds.c), the
               sqlite3 program as a session (sqlite.c), what the sessions share (session.c),
               connections, catalog, SQL tokenizer, data sources,
               changed cells turned into UPDATEs (edit.c)
src/docker     Docker and Podman: endpoint, Engine API engine, decoders and the machine, Compose
               topology and pods, graph layout (pure geometry), the podman program asked for a
               socket (podman.c)
src/kube       Kubernetes, read only: objects and their decoders, the cluster as lists kept by
               watches (model.c), cards, health and links (topology.c), `kubectl proxy` on a
               Unix socket and the lists and watches through it (engine.c)
src/pcb        circuit boards: the board as layers of shapes (pcb.c), the Gerber, Excellon and
               KiCad readers, the renderer that draws a board into pixels (render.c)
src/mesh       3D models: the model as triangles (mesh.c), the STL reader, text and binary
               (stl.c), the renderer that draws a model into pixels (render.c)
src/gfx        gfx.h and its two backends: renderer_metal.m (Metal, macOS) and renderer.c
               (OpenGL 3.3), with batch.c shared by both; fonts, shaping, glyph atlas
src/app        the executable; the map of its files is the comment at the top of app.h
tests          unit tests (test_*.c), scripted stand-ins (fake_*.c), external checks (*_check.c)
tests/app      application tests (<area>/<name>.wye), their fixtures (fixtures/), and the
               input scripts and expected files of the smoke targets
tests/data     test fixtures
fuzz           one file per fuzz target, fuzz_main.c is the bundled driver
queries        Wye's own tree-sitter queries, one folder per language
extensions     wye.h (the extension API for C compiled to WASM) and an example
icons          Wye's own SVG icons, embedded at build time
tools          fetch_grammars.py, gen_unicode.py, gen_case_fold.py (generators),
               mutate.py (mutation testing),
               check_app_globals.py (no state of src/app outside App, AppWindow and Wye)
third_party    vendored tree-sitter and grammars, at pinned commits
cmake          embed.cmake (files into C arrays), version.cmake
packaging      macOS Info.plist, the Nix package, the image of `make ci-linux` (ci/Dockerfile)
documentation  the documentation: one file per feature, with its settings, and every setting
               in settings.example.jsonc
.wye           this project's own tasks.json, as Wye reads it
```

### Dependency rule

Modules are stacked; a module may only include modules below it. The CMake targets state the
exact graph:

```
wye_base <- wye_os <- wye_telemetry <- wye_text <- wye_language <- wye_display <- wye_editor
wye_text <- wye_workspace (also holds src/ui/layout.c)
wye_base <- wye_term
wye_text <- wye_a11y <- wye_window (the tree's texts are ropes)
wye_language + wye_workspace <- wye_collab, wye_ext
wye_os <- wye_net
wye_text <- wye_office
wye_net + wye_record <- wye_browser
wye_net + wye_language + wye_workspace + wye_office + wye_browser <- wye_ai
wye_ai <- wye_predict <- wye_voice (which reuses predict_fetch for its downloads)
wye_net <- wye_docker
wye_net <- wye_kube
wye_base <- wye_pcb
wye_base <- wye_mesh
wye_os <- wye_device
wye_os <- wye_record (the system's encoder is in wye_os: src/platform/record_avf.m)
wye_language <- wye_debug
wye_net <- wye_db (which runs the sqlite3 program through net/spawn)
wye_os + SDL3 <- wye_window        wye_base + FreeType/HarfBuzz/Metal or GL <- wye_gfx
everything <- wye (src/app)
```

Everything except `wye_window`, `wye_gfx` and `src/app` is headless and must stay so: it is
what the tests, the fuzzers, `wye-relay`, `wye-host` and `wye-gdb` link. Never include `gfx/`, `platform/window.h`
or `app/` from a headless module. If a feature needs both, the logic goes in the headless
module with tests, and only what is drawn goes in `src/app`.

## Rules that hold everywhere

Breaking one of these is a design error, not a style issue.

- **Positions that outlive an edit are `Anchor`s, never offsets.** Diagnostics, breakpoints,
  excerpts, selections, remote cursors: all anchors. A numeric offset is valid only against the
  snapshot it was computed from.
- **Every edit is an `Operation`**, local or remote, and is serializable (`op_encode` /
  `op_decode`). Undo is itself an operation and only reverts the local replica's edits.
- **Background work gets an immutable `BufferSnapshot`**, never the live buffer. Results come
  back to the main thread through a channel.
- **Every command is a named action**, callable from the keymap, the palette, menus, scripts,
  extensions and agents. No behaviour reachable only from a key handler.
- **Commands a user should find are in the menus too** (`src/app/menus.c`): the menu bar, and
  the context menu of what they act on.
- **Almost everything is written by hand.** Allowed libraries: SDL3, OpenGL (Metal on macOS,
  which is part of the system), FreeType, HarfBuzz, tree-sitter, OpenSSL 3 for TLS alone,
  included only by `src/platform/tls.c`, and AVFoundation (with CoreMedia and CoreVideo, part
  of macOS) for encoding video alone, included only by `src/platform/record_avf.m`. Elsewhere
  video goes through the `ffmpeg` program, run as a child process, not linked.
  Do not add a dependency; JSON, regex, HTTP, crypto, PNG, SVG, the WASM interpreter and the
  LSP/DAP/MCP/ACP clients are in this repository on purpose.
- **Input from outside is hostile**: files, sockets, language servers, debug adapters, models,
  extensions. Decoders return failure on malformed input, never assert on it, and each has a
  fuzz target.
- **Nothing in a project runs before the person has trusted the folder** (`config_is_trusted`):
  project-defined servers, downloaded programs, extensions with native code.
- **One process holds every window, so `src/app` keeps no state in globals.** What outlives a
  call belongs to the project (`App`, one per open folder, shared by its windows), to a
  window (`AppWindow`, reached as `app->win`) or to the process (`Wye`): see the top of
  `src/app/app.h`. A `static` that can change, at file level or inside a function, fails the
  test `app_globals` (`tools/check_app_globals.py`), whose allow-list names the few that are
  one per process on purpose, each with its reason.

## C conventions

Formatting is `.clang-format` (LLVM base, 4 spaces, 100 columns, includes not sorted), applied
with `clang-format`, which must be installed. The tree is not formatted uniformly, so
`clang-format -i` on a whole file also rewrites lines you did not touch. Format only the lines
you changed, so the diff stays yours:

```sh
git clang-format --diff HEAD -- path...   # what it would change, on lines changed since HEAD
git clang-format HEAD -- path...          # apply it
clang-format -i --lines=120:180 path      # one range of lines, when git cannot tell
clang-format --dry-run --lines=120:180 path   # check a range; silent when it is formatted
```

`git clang-format` sees every uncommitted change in a file, including someone else's in the
same working tree; check its `--diff` first. Lines moved without changes are not formatted.
`make format` rewrites the whole tree: run it only when asked.

`make format-check` fails when lines changed since `BASE` (default `main`, uncommitted changes
included) are not formatted, and prints the fix. CI runs it on every pull request and push with
`clang-format` 23.1.8; use version 23 locally (`pip install clang-format==23.1.8` if another is
installed) so the two agree.

- **Standard**: C11, `CMAKE_C_EXTENSIONS OFF`, with `_POSIX_C_SOURCE=200809L`, `_DARWIN_C_SOURCE`
  and `_DEFAULT_SOURCE` defined globally. Must build with clang and gcc, on macOS and Linux.
- **Warnings**: `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes`. In practice:
  every function used in one file is `static`; functions without parameters are declared
  `(void)`; no shadowed locals.
- **Types** from `base/base.h`: `u8 u16 u32 u64 i8 i16 i32 i64 usize f32 f64`. Macros there:
  `ARRAY_LEN MIN MAX CLAMP ALIGN_UP KB MB UNUSED`.
- **Assertions**: `ASSERT` is on in every build, including release, so fuzzers turn a broken
  invariant into a crash. Use it for invariants of our own code only. `DASSERT` is for checks
  too hot for release.
- **Strings** are `Str` (pointer + length, not NUL-terminated, never owning). `S("literal")`,
  `STR_ARG(s)` with `"%.*s"`, `str_fmt(arena, ...)`, `str_cstr(arena, s)` when a C API needs a
  terminator.
- **Memory**: lifetimes are grouped in arenas (`base/arena.h`). Temporaries use the per-thread
  scratch arena:
  ```c
  ArenaMark scratch = scratch_begin(NULL); // or the arena results are returned in
  ...
  scratch_end(scratch);
  ```
  Pass the arena the caller will receive results in to `scratch_begin`, so the two never alias.
  Growable arrays are `Array(T)` from `base/array.h` (malloc-backed, `array_push`, `array_free`).
  Tree and rope nodes are immutable and reference counted; a missed release shows up as an
  ASan leak, a double one as a use-after-free.
- **Names**: `snake_case` functions prefixed by their module (`buf_`, `rope_`, `str_`, `os_`,
  `lsp_`, `app_`...), `PascalCase` types declared as `typedef struct Name { ... } Name;`,
  `UPPER_CASE` enum values and macros, `k_` for static constant tables, `g_` for the few globals.
- **Headers**: `#ifndef WYE_NAME_H` guards, includes relative to `src/` (`#include "text/buffer.h"`),
  the module's own headers first and system headers after a blank line. Each header opens with
  a comment saying what the module is and how it is meant to be used.
- **Errors**: functions return `bool` (or `NULL`) and, where a message helps, fill a `Str *error`
  allocated in the caller's arena. No `errno`-style globals, no `exit` outside `main`.
- **Tables over code**: actions, default keys, menus, languages, servers, file icons and theme
  colors are static tables or X-macros (`THEME_COLORS(X)`, `FILE_ICONS(X)`). Extend the table.
- **Comments** say why, or what the reader cannot see from the code, in plain sentences. No
  banners, no restating the line below, no names of people, tickets or dates.
- **Platform code** stays in `src/platform`. The compiler's own macros (`__APPLE__`,
  `__linux__`) are asked only there: elsewhere code asks `if (OS_MACOS)` from
  `platform/os.h`, which keeps both branches compiled on every system, and `#if OS_MACOS`
  only chooses between tables of constants (default keys, font paths, the names of
  downloads). The exceptions are `gfx/gl.h` and the feature-test macro at the top of
  `language/install.c`, which must come before every include; SDL only
  in `window_sdl.c`, OpenGL only in `gfx/renderer.c`, Metal only in `gfx/renderer_metal.m`,
  Objective-C only in `cocoa.m`, `accessibility_cocoa.m`, `renderer_metal.m` and `record_avf.m`. The application never asks which
  backend it has: a change to what is drawn goes in both, and is checked on both
  (`-DWYE_RENDERER=OPENGL` builds the OpenGL one on macOS).

## Tests

`tests/test.h` is the framework for example tests, and `tests/prop.h` adds property tests on
top of it (see Property tests below):

```c
#include "test.h"

TEST(rope_insert_at_end) {
    ...
    CHECK(cond);
    CHECK_EQ(a, b);          // integers
    CHECK_STR(str_a, str_b); // Str
}
```

- A test registers itself; the name is what the runner's filter matches, so start it with the
  area (`buffer_`, `lsp_`, `wasm_`, `relay_`...). Checks record a failure and carry on.
- One runner, `wye_tests`, capped at 4096 tests (`g_tests` in `tests/test_main.c`).
- A test makes its folders and files with `test_temp_dir` and `test_temp_file` (`tests/test.h`),
  or names them to `test_temp_path`: the runner removes them when the test ends, passed or
  failed. A test that crashes leaves its own behind.
- Tests are hermetic: no network, no dependence on the
  person's configuration. Protocols are tested against the scripted stand-ins in `tests/`
  (`fake_lsp`, `fake_dap`, `fake_gdb`, `fake_board`, `fake_model`, `fake_mcp`, `fake_mcp_http`, `fake_acp`,
  `fake_pg`, `fake_docker`, `fake_kube`, `fake_whisper`, `fake_remote`, `fake_github`,
  `fake_gitlab`, `fake_bitbucket`, `fake_kernel`, `fake_browser`,
  `fake_ffmpeg`), which
  run as real
  child processes; their paths reach the tests as compile
  definitions (`WYE_FAKE_LSP`...).
- Everything runs under ASan + UBSan and again under TSan. A sanitizer report is a failure.
- **A bug fixed is a test added**, written first and seen to fail.
- **Every feature is covered**, as far as its nature allows, by every kind of test that fits it,
  not by one alone:
  - example tests (`TEST`) for the cases a person would think of;
  - **property tests** (`PROP`, in `tests/test_properties.c`) for what must hold on every
    input: round trips (encode and decode, write and parse, undo and redo), agreement with a
    simple model (a byte array for the rope, a naive search, a slow algorithm), invariants
    after any sequence of operations, convergence;
  - **mutation testing** (`make mutate`) of the feature's source files, to find behaviours
    no test pins down; a surviving mutant gets a test, or `mutate: ignore` when it is
    equivalent;
  - a fuzz target for anything that reads untrusted input, application tests (`tests/app/`)
    and the area's smoke target for what a person sees, and the external checks (`make pg`,
    `make docker`...) where they exist.

  Code that cannot have one of these (a property with no simple statement, a mutant in
  drawing code no headless test reaches) says so in the Limits of its page in `documentation/`.

### Application tests (`tests/app/<area>/<name>.wye`)

One behaviour per file: a header (`project FIXTURE`, `open PATH`, `settings JSON`, `keymap
JSON`, `window W H`, `tags ...`, `watcher`, `exits N`, `model` for the scripted model, `git` for
a project that is a repository, `github` (`gitlab`, `bitbucket`) for one with a scripted GitHub
(GitLab, Bitbucket Cloud) of its own, `stash FILE` for one with a stashed change to `FILE`,
`history FILE` for one where `FILE` has commits of five ages,
`docker NAME` and `kube NAME` for a scripted Docker or kubectl playing
`tests/data/docker/NAME.json` or `tests/data/kube/NAME.json`, `browser NAME` for a scripted
browser playing `tests/data/browser/NAME.json`, `podman NAME` for a scripted podman program that
serves `tests/data/docker/NAME.json`, `lsp` for one whose language servers start (the scripted
`tests/fake_lsp.c`, named in `settings`), `signed-out` for a repository with a GitHub remote and
no sign-in, `repo FOLDER NAME BRANCH` for a second repository beside the project), a line `---`,
then script commands, ending
with `quit`. `make app-test` runs them (`build/debug/wye_app_test`), each as
`wye --test FILE --no-lsp PROJECT` with its own copy of `tests/app/fixtures/FIXTURE` and its own
`WYE_CONFIG_DIR` under `build/app-test/`. In a test the clock moves only with `advance MS`, the
application settles (no frame, animation, pool job, scan or disk change pending) after every
command, and `wait` is refused. Checks are `expect QUERY VALUE`, `expect-not`, `expect-match`,
`expect-no-match`,
`expect-visible TARGET`, `expect-hidden`; `dump` prints every query. Queries are answered by
`app_query` and targets by `app_target`, both in `src/app/query.c`: extend them there, and the
tables of `documentation/testing.md`. Exit status: 0 passed, 1 an expectation failed, 2 the test
is malformed. Write tests from the behaviour in the user's terms, not from the code; start a new
one from `dump`.

### Application scripts (`tests/app/*.script`)

Run with `wye --hidden --script FILE PROJECT`. One command per line, `#` starts a comment.
The interpreter is `script_step` in `src/app/script.c`; these are the commands (a test has them
too, plus those of the previous section):

| Command | Effect |
| --- | --- |
| `key cmd-shift-p` | A key press with modifiers; `key cmd-shift-7 /` also gives the character the key types with Shift on the imitated layout |
| `text some text` | Typed text, one event per character; `\n` is Enter, `\t` is Tab |
| `text-file PATH` | Types the first line of a file |
| `click X Y [N] [mods]`, `rclick X Y`, `drag X1 Y1 X2 Y2 [mods]`, `move X Y`, `scroll X Y DY [DX]` | Mouse, in points |
| `menu Edit > Uppercase` | Chooses a menu item by its titles |
| `tray New Window` | Chooses an item of the menu bar icon's menu by its title |
| `action NAME` | Runs a named action |
| `wait MS` | Waits real time |
| `wait-for TEXT` | Waits (up to 20 s) until the active buffer contains TEXT; `\n` allowed; on a terminal tab, its screen and scrollback |
| `wait-debug TEXT` | The same on the debugger's state text |
| `wait-db TEXT` | The same on the data sources' state text (panel, grids, Output tab) |
| `wait-docker TEXT` | The same on the Containers tab's state text (boxes, cards, links, detail) |
| `wait-podman TEXT` | The same on the Podman tab's state text |
| `wait-kube TEXT` | The same on the Kubernetes tab's state text (engine, boxes, cards, links, detail) |
| `wait-browser TEXT` | The same on the state text of the agents' browsers and the Browser tab |
| `wait-voice TEXT` | The same on voice input's state text |
| `wait-lsp TEXT` | The same on what the language servers said of the active text (the queries `hover`, `completion`, `lens.lines`, `swatches`, `inline-completion`, `linked-edit` and `status`, a line each) |
| `wait-tests TEXT` | The same on the last test run's summary (`running`, `N passed, N failed, N skipped`) |
| `wait-coverage TEXT` | The same on the coverage loaded (the queries `coverage.summary` and `coverage.reports`) |
| `wait-python TEXT` | The same on what the Python Console's terminal holds |
| `wait-notebook TEXT` | The same on the notebook's state text (kernel, cells, outputs, input) |
| `wait-data TEXT` | The same on the table of a Python value in the dock (the query `data`) |
| `wait-file PATH` | Waits (up to 120 s) until a file exists, while a shell drives Wye through `wye ctl` (refused in a test) |
| `clipboard-image PATH` | A picture of the project on the hidden window's private clipboard, as if copied |
| `voice-audio PATH` | A WAV file voice input and screen recording hear instead of the microphone (a hidden window never opens the microphone) |
| `wait-record TEXT` | The same on screen recording's state text (`state`, `finished`, `file`, `frames`, `dropped`, `error`) |
| `debug-state PATH`, `db-state PATH`, `docker-state PATH`, `podman-state PATH`, `kube-state PATH`, `browser-state PATH`, `voice-state PATH`, `record-state PATH`, `keycast-state PATH`, `dump-syntax PATH` | Write state to a file for the Makefile to check |
| `shot PATH` | Screenshot (BMP) |
| `tray-shot PATH` | macOS: the menu bar icon and its open menu as the system draws them (BMP); they show on the screen for a moment |
| `expect QUERY VALUE`, `expect-not`, `expect-match`, `expect-no-match`, `expect-visible TARGET`, `expect-hidden`, `dump [PATH]` | Checks and the state (see above); a failure exits with 1 |
| `click TARGET [mods]`, `double-click`, `triple-click`, `middle-click`, `rclick`, `hover`, `drag T to T`, `drag T by DX DY`, `scroll T by DX DY` | Mouse on named targets: `tab "a.c"`, `tab-close`, `tree "src"`, `picker N`, `pane N`, `divider N`, `sidebar-edge`, `status`, `text ROW:COL [in pane N]`, `gutter N`, `run N` (the ▶ beside line N), `cell N` and `cell-prompt N` (a notebook's), `grid-column NAME` |
| `disk-write PATH TEXT`, `disk-append`, `disk-delete`, `disk-mkdir`, `disk-rename FROM TO`, `disk-touch` | Change the project on disk and tell the editor |
| `hold-loads on`, `hold-loads off` | Files read in the background wait to start, so a test sees them loading |
| `hold-hot-exit on`, `hold-hot-exit off` | Unsaved texts to keep wait to be written; off writes them newest first and finishes them oldest first |
| `release` | Every modifier key let go (a `key` press leaves them held until this) |
| `window-focus on`, `window-focus off` | The window gains or loses the keyboard, as switching to another program does |
| `restart` | Shut the workspace down and start it again |
| `window N [COMMAND]` | Window N comes to the front and takes the commands that follow; with a command, only runs it there. `expect window N QUERY VALUE` asks window N |
| `restart-all` | Every project shut down and the set of windows restored from the session, as after quitting |
| `advance MS`, `settle`, `nosettle` | The test's clock and settling (`advance` only with `--test`) |
| `quit` | Ends the run |

A smoke script can check with `expect`; most smoke targets also check the files left behind
(`cmp`, `grep`), and several require stderr to be empty. An unknown command, key or action
exits with 2. Prefer `wait-for` to `wait`. A hidden window has a private clipboard. `@DIR@` and
`@EXT@` in a script are replaced by the Makefile with `sed`.

Rules for running the application from an agent:

- **Always `--hidden`.** A visible test window receives the person's real keystrokes.
- **Always a throwaway `WYE_CONFIG_DIR`** (and `WYE_TRASH_DIR` if files are trashed), so the
  person's settings, sessions and Trash are never touched. Usually also `--no-session`, and
  `--no-lsp` unless servers are the point.
- Never point a run at `~/.config/wye` or at this repository as a project to be modified.
- A `wye PATH` hands its path to the Wye that runs with the same configuration folder and
  ends. With a throwaway `WYE_CONFIG_DIR` that is never the person's Wye; a run with
  `--script`, `--test`, `--screenshot` or `--bench` hands nothing over, and `--new-process`
  says so for any other.

Useful flags: `--script`, `--test`, `--hidden`, `--no-session`, `--no-lsp`, `--screenshot`, `--size`,
`--line`, `--wrap`, `--bench N`, `--bench-type`, `--bench-record`, `--bench-lsp`,
`--bench-containers`, `--bench-windows N`, `--new-window`, `--new-process`,
`--host SOCK`, `--join SOCK`, `--demo-peer`, `--version`. `wye ctl ...` is a client of a running
window's control socket (`documentation/agent-threads.md`); a run of your own should not leave a
window on a project you then drive, other than a throwaway one.

Environment: `WYE_CONFIG_DIR` (else `$XDG_CONFIG_HOME/wye`, else `~/.config/wye`),
`WYE_DATA_DIR`, `WYE_TRASH_DIR`, `WYE_IGNORE_INSTALLED_SERVERS`, `WYE_COLLAB_INVITE_FILE`,
`WYE_RELAY_PASSWORD`, `WYE_DEVICES_DIR` (a folder that stands for the system's serial ports and
bootloader drives), `DOCKER_HOST`, `DOCKER_CONFIG` and `DOCKER_CONTEXT` (the Containers tab),
the AI key named by `ai.api_key_env` (default `ANTHROPIC_API_KEY`), the variables data sources
name as `"password": "$NAME"`, the transcription key named by
`voice.api_key_env`, and `PGPASSFILE`. A run with voice input also sets
`WYE_DATA_DIR`, where the Whisper models and the server's log go. A run that has data
sources sets `PGPASSFILE` to a missing file, so the person's `~/.pgpass` is not read.

### Fuzzing

Each `fuzz/fuzz_NAME.c` defines `LLVMFuzzerTestOneInput`. With the `fuzz` preset they are
libFuzzer binaries (CI); otherwise `fuzz/fuzz_main.c` drives them with random input:

```sh
build/sanopt/fuzz_rope --seconds 60
build/sanopt/fuzz_rope --seed 12345 --iters 1   # reproduce: a failure prints this line
```

Other driver flags: `--max-len`, `--replicas` (convergence). `fuzz_converge.c` is also compiled
into `wye_tests`.

### Property tests

`tests/prop.h` is a property framework on top of `test.h`; the properties are in
`tests/test_properties.c`, the framework's own tests in `tests/test_prop.c`.

```c
PROP(rope_prop_split_and_join_restore_the_text, 200) {   // name: area, then _prop_
    Str text = prop_utf8(p, 80);                          // generators draw from `p`
    u32 at = prop_u32(p, (u32)text.len);
    prop_note(p, "split at %u", at);                      // printed with a counterexample
    ...
    PROP_CHECK_STR(got, want);                            // like CHECK: records and carries on
}
```

Generators record their draws; shrinking edits the record, so a property built from
`prop_u32`, `prop_more`, `prop_utf8`... shrinks with no shrinker written. Free what a body
allocates even when a check fails (it runs many times). A failure prints a
`WYE_PROP_REPLAY="..."` line that reruns only the shrunk case. Runs are deterministic (the seed
comes from the name); `WYE_PROP_SEED=random`, `WYE_PROP_SCALE=N` and `WYE_PROP_VERBOSE=1` are
for exploring. A property that fails is a bug found: add an example test for it as well.

### Mutation testing

`tools/mutate.py FILE --filter WORDS` (or `make mutate SRC=... FILTER=...`) makes small bugs in
`FILE` one at a time, rebuilds `wye_tests` in `build/mutate` and runs the filtered tests; it
never writes the source tree. Survivors are behaviours no test pins down: write the test, or
mark an equivalent mutant's line with `mutate: ignore` and why. Narrow long runs with
`--function`, `--diff main`, `--sample N`; `--list` shows the mutants without building.
`python3 tools/mutate.py --self-test` (also in `ctest`) checks the tool itself.

## Recipes

Source files are listed by hand in `CMakeLists.txt` (no globs, except the icons). A new `.c`
file that is not added there is not built.

**A source file.** Add it to its module's `add_library` (or to `add_executable(wye ...)` for
`src/app`), and to the file map at the top of `src/app/app.h` if it is an app file.

**A test file.** Add `tests/test_x.c` to `add_executable(wye_tests ...)`.

**A fuzz target.** Add `fuzz/fuzz_x.c`, then add `x` to three lists that must stay equal: the
`foreach(target ...)` in `CMakeLists.txt`, the loop of `fuzz:` in the `Makefile`, and `targets`
in the `fuzz` job of `.github/workflows/ci.yml`.

**An application test.** `tests/app/<area>/<behaviour>.wye`, nothing else to register: the
runner finds it. A fixture is a folder in `tests/app/fixtures/` (a file a fixture's own
`.gitignore` names needs `git add -f`).

**A smoke target.** Script in `tests/app/`, target in the `Makefile` (also in `.PHONY` and in
the comment at the top), its name in the macOS job of `ci.yml`, a line in the README.

**An action.** Write `static void act_x(App *app, int a, int b)` and add a row to `k_actions`
in `src/app/workspace.c`; names are `kebab-case`. Add a default key to `k_default_keymap` in
`src/app/settings.c` if it deserves one, and an entry to `k_bar` or a context menu in
`src/app/menus.c` if a user should find it. Actions with an argument (`open-project:PATH`) are
handled at the top of `app_run_action`. Document the key in the feature's file in
`documentation/` (and in `documentation/keymap.md` and `commands-and-menus.md`).

**A control.** Buttons, checkboxes, badges, cards and text fields are drawn by
`src/app/widgets.c` (`ui_button`, `ui_checkbox`, `ui_badge`, `ui_card`) and `field_draw`; lay a
button out with `ui_button_width`. Spacings and corner radii are the `UI_*` constants of
`src/app/app.h`, turned into pixels with `px`. Do not draw a button with `gfx_rect_styled` and
numbers of your own, and do not define another `px`. What the kinds are for is in
[documentation/interface.md](documentation/interface.md).

**A setting.** Field in `Settings` (`src/workspace/config.h`), default in `settings_default`,
parsing with clamping in `settings_load` (`config.c`), its line in `settings_write` and its
row in `src/workspace/settings_schema.h` (what the Settings tab shows; a test fails without
it), a test in `tests/test_workspace.c`, an
entry in [documentation/settings.example.jsonc](documentation/settings.example.jsonc), which
lists every key, and the same key in the "Settings" example of its feature's file in
`documentation/`.
Unknown keys are ignored and a file that does not parse keeps the previous values.

**A theme color.** Add it to `THEME_COLORS` in `config.h`; the `Theme` struct, the names and
the parser follow from the X-macro. Give it a value in every built-in theme.

**A built-in language.**
1. Add the grammar and its pinned commit to `GRAMMARS` in `tools/fetch_grammars.py`, run
   `python3 tools/fetch_grammars.py tree-sitter-x`, add a row to `third_party/README.md`.
2. Write `queries/x/folds.scm`, `indents.scm`, `outline.scm` (and `highlights.scm` or
   `injections.scm` only if upstream's will not do).
3. `CMakeLists.txt`: parser and scanner in `wye_grammars`, the queries in `embed_text(...)` as
   `k_query_x_KIND`; a scanner that includes its own headers needs `INCLUDE_DIRECTORIES`.
4. `src/language/language.c`: `GRAMMAR(x)`, `QUERIES(x)`, a row in `k_builtin`.
5. If it has a language server: `k_default_servers` in `src/language/lsp.c` and a `Recipe` in
   `src/language/install.c`, modelled on the existing ones; then `make servers`.
6. An icon rule in `src/app/file_icons.c`, a test in `tests/test_language.c`, the language in
   the README's list.

A language that does not need to be built in is an extension: see
[documentation/extensions.md](documentation/extensions.md) and `extensions/example/`.

**An icon.** Drop an SVG in `icons/`; the build embeds every `icons/*.svg` and generates
`file_icons.h`. Re-run CMake if it does not notice.

**A dependency brought up to date.** When a feature leans on something pinned (a grammar or
the tree-sitter runtime in `third_party/`, an action or a tool version in
`.github/workflows/ci.yml`, the image of `packaging/ci/Dockerfile`), check first whether
upstream has a newer version, and whether it is one the feature needs: a fix for a bug the
feature would hit, a construct the grammar did not parse, a node or field the queries want.
Compare each `COMMIT` with upstream (`git ls-remote https://github.com/OWNER/REPO HEAD`, the
latest tag, and the files the commits in between touch: a change to tests, README or bindings
alone is not worth taking). To update:
1. A grammar: its commit in `GRAMMARS` (or `PACKAGES`, for one published on npm) in
   `tools/fetch_grammars.py`, then `python3 tools/fetch_grammars.py tree-sitter-x`; the
   version and size in its row of `third_party/README.md` and in the comment above its entry.
2. The runtime: `lib/src` and `lib/include` of the release copied over
   `third_party/tree-sitter/src` and `include` (check first that the files vendored are the
   previous release's, unchanged), and its `COMMIT`.
3. An action or a tool: its version in `ci.yml` and everywhere the version is written
   (`grep -rn` the old number outside `third_party/` and `build/`), after reading the release
   notes for breaking changes.

Then `build/debug/wye_tests language` and `syntax` (every query must still compile),
`make werror`, `make test`, `fuzz_syntax` for at least 30 s, and for the runtime
`make converge DURATION=60`. Say which dependencies were left behind, and why.

## Do not edit

- `third_party/`: vendored at pinned commits (each folder has a `COMMIT` file), about 230 MB of
  generated C. Refresh with `tools/fetch_grammars.py`; never patch by hand. Exclude it from
  searches (`grep -r ... src tests fuzz`), it will drown every result.
- `src/base/grapheme_table.inc`, `src/base/width_table.inc`, `tests/data/grapheme_cases.txt`:
  generated by `tools/gen_unicode.py` (needs Python 3.15+).
- `src/base/case_fold_table.inc`: generated by `tools/gen_case_fold.py` from Unicode's
  `CaseFolding.txt`.
- Anything under `build/`: generated (`embedded_queries.c`, `embedded_icons.c`,
  `generated/version.h`, `generated/file_icons.h`), git-ignored, and also used as scratch space
  by earlier work. `compile_commands.json` at the root is a symlink into it.
- `extensions/example/example.wasm` is built from `example.c` by `extensions/example/build.sh`;
  change the source and rebuild, and remember the build copies it into the test extension.

## Documentation

- **Every change that a person can see updates [documentation/](documentation/README.md) in
  the same change**: a new feature gets its own file there (and a line in its index), and a
  changed one has its file corrected. That covers a new or changed action, key, menu entry,
  setting, config file, flag, environment variable or limit. A feature with settings shows
  them in a complete `jsonc` example, each key with its default and its possible values or
  range. The code is the reference: check names, defaults and keys against `k_actions`,
  `k_default_keymap`, `src/app/menus.c` and `settings_load` rather than against another page.
- **Every change to the interface takes the pictures again, in the same change**: all of
  `documentation/screenshots/`, which the README and the pages show, with `make screenshots`
  (macOS, needs a display). Look at each picture afterwards: the README's first of all. A
  picture that shows the old interface is as wrong as a page that describes it. A change that
  a picture should show and none does gets a script in `tests/app/screenshots/` or
  `tests/app/readme/`. The pictures hold the time of day and commit names, so they differ a
  little at every run: that is not a reason to leave them out. Where there is no display, say
  that they were not taken.
- A page says what the feature is, how to use it (keys and menus), its settings, and its
  **Limits**: what is not done. A change in behaviour corrects all of them.
- State is reported honestly, in the page's Limits and in the README's "State" table: what was
  shown by a machine and what still needs a person. Do not upgrade a claim you did not verify.
- A new make target, flag, setting or language also goes in the README.
- Prose is plain English in short sentences, wrapped at 100 columns, tables for keys and
  commands. No marketing words, no emoji.
- Do not create planning or summary documents unless asked.

## Secrets

Never write a key into a file, a script, a test or a log. The real secrets Wye reads are the
model key, from the environment variable named by `ai.api_key_env`, a transcription service's key
for voice input, from the one named by `voice.api_key_env`, and database passwords, from
`op read`, an environment variable, `~/.pgpass` or a password field, never from the settings. Run with the 1Password CLI:

```sh
op run --env-file=.env.tpl -- build/release/wye .
```

where `.env.tpl` holds a reference such as `ANTHROPIC_API_KEY=op://Company/Anthropic/api-key`.
Tests never need a real key: `make smoke-agent` and `tests/test_ai.c` use `tests/fake_model.c`
with a placeholder. Do not make a request to a real model service from a test.

## Git and CI

- The repository uses **SHA-256 object names**. Tools that assume SHA-1 fail on it;
  `actions/checkout` must be v6.0.3 or later.
- Commit only when asked. Subject in the imperative, capitalised, no trailing period ("Add
  Elixir and Erlang"); body in prose paragraphs saying what changed for the user, wrapped at
  about 72 columns.
- A commit message never names the tool or the model that wrote it: no `Co-Authored-By`
  trailer, no "Generated with" line, no model name or version. The same holds for pull request
  descriptions.
- Never commit `build/`, `compile_commands.json`, `.cache/`, `fuzz/corpus/`, `crash-*`.
- Push with the upstream named as the local branch (`git push -u origin <branch>`); no force
  push without being asked.
- Leave as little on disk as possible, after every build, test or fuzz run and at the end of
  every feature, not only when the work is merged. Each build folder takes 1 to 6 GB, and each
  worktree has its own. Once a result has been read, remove what produced it and is no longer
  needed: build folders of presets you will not use again (`sanopt`, `fuzz`, `coverage`,
  `mutate`, `release`, `ci-linux`, `bench`, `readme-shots`...), the worktrees the work no
  longer needs (`git worktree remove`, then `git worktree prune`), the `build/` folders of
  worktrees that stay, and logs, pictures, crash files, fuzz corpora and throwaway projects
  or configuration folders left in `build/` or `/tmp` as scratch space. Keep only the build
  folder you are still iterating in. Before removing a build folder, check that no other
  session is using it (a process running in it, or files changed in the last minutes).
  In `/tmp`, remove your own `/tmp/wye-<feature>/`; of the rest, only what tests left (`wye_*`,
  `wye-*-test-*`) more than a day ago, and never a folder with a `.git` that has uncommitted
  changes. Other projects and sessions use `/tmp` too.
  Never remove a worktree that holds uncommitted changes or commits that are neither merged
  nor pushed, and never touch one in use: locked (`git worktree list`), or with a process
  running in it (`lsof +D PATH`). Kill test helpers left running (a `fake_*` from a run that
  ended).
- CI (`.github/workflows/ci.yml`): Linux clang (`-Werror`) and gcc run `make test` on the
  headless modules; macOS builds everything with `-Werror`, runs `make test`, the smoke targets
  (allowed to fail: they need a window server) and a release build; a format job runs
  `make format-check` against the base of the pull request or the previous push; a libFuzzer
  job runs every target for a minute, one per core, each into its own log (the job prints only
  the stats, and the report of a target that fails); the convergence run is nightly. Code in headless modules must therefore
  compile on Linux with both compilers even though development happens on macOS.
  `make ci-linux` runs the two Linux jobs in a container; the macOS job is the same commands
  run here. What differs from a real run is in `documentation/building.md`.
- gcc's ASan runs the tests with `detect_stack_use_after_return=0`; do not "fix" that.
