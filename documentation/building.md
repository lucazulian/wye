# Building Wye

Wye is built with CMake and Ninja. A `Makefile` at the root wraps the CMake presets, so every
common task is one `make` command. This page lists what you need, every `make` target, the
presets and build options, and how to make the macOS application bundle. If you work on Wye
itself, also read `AGENTS.md` at the root of the repository: it says which checks to run
before a change is done.

## What you need

| Needed for | What |
| --- | --- |
| Everything | A C11 compiler (clang or gcc), CMake 3.20 or later, Ninja |
| Everything | OpenSSL 3 (used for TLS only) |
| The editor window (`wye`) | SDL3, FreeType and HarfBuzz, found with `pkg-config`, and something to draw with: Metal on macOS (part of the system), OpenGL 3.3 elsewhere |
| Screen recording | On macOS nothing (AVFoundation is part of the system); elsewhere the `ffmpeg` program at run time, not to build (see [Screen recording](recording.md)) |
| Working on Wye: formatting changes, `make format` | `clang-format` (not needed to build) |
| `make app` | macOS, with `iconutil`, `plutil` and `codesign` (part of the system) |

tree-sitter and its grammars are in the repository (`third_party/`); nothing else is
downloaded at build time.

When SDL3, FreeType, HarfBuzz or OpenGL is missing, the build does not fail: it says
`building headless only` and builds everything except the editor window. You then get the
tests, the fuzz targets, `wye-relay` and `wye-host`, but no `wye`. Set `WYE_APP=ON` (see
below) to make a missing library an error instead.

On macOS the editor draws with Metal and OpenGL is not needed. The two draw the same pixels.
To build the OpenGL renderer on a Mac, for example to compare them, give it a folder of its
own:

```sh
cmake --preset release -B build/opengl -DWYE_RENDERER=OPENGL
cmake --build build/opengl --target wye
```

### macOS

```sh
brew install cmake ninja pkg-config openssl@3 sdl3 freetype harfbuzz clang-format
```

The build takes Homebrew's `openssl@3` even when a newer `openssl` is linked. Set
`OPENSSL_ROOT_DIR` (as an environment variable or a CMake variable) to use another OpenSSL.

### Linux

The headless part needs only:

```sh
sudo apt-get install cmake ninja-build libssl-dev     # Debian, Ubuntu
sudo dnf install cmake ninja-build openssl-devel      # Fedora
```

To work on Wye, also install `clang-format`: the package `clang-format` on Debian and Ubuntu,
`clang-tools-extra` on Fedora.

For the editor window, also install `pkg-config` and the development packages of SDL3,
FreeType, HarfBuzz and OpenGL. CMake looks them up with `pkg-config` under the names `sdl3`,
`freetype2` and `harfbuzz`.

### Nix

Without Homebrew or a distribution's packages, Nix builds the editor on macOS and Linux from
the checkout, with every dependency taken from nixpkgs:

```sh
nix-build              # the editor in ./result: ./result/bin/wye
nix-env -if .          # or install it in your profile
```

`default.nix` at the root takes nixpkgs from `<nixpkgs>` (pass another with
`--arg pkgs 'import /path/to/nixpkgs {}'`) and calls `packaging/nix/package.nix`, an ordinary
`callPackage` derivation that an overlay or a flake can call too. It builds only `wye`, with
`WYE_APP=ON`, in nixpkgs' `Release` build type, and installs:

| System | What | Where |
| --- | --- | --- |
| macOS | The application bundle, as `make app` makes it, with an ad-hoc signature | `result/Applications/Wye.app`, and `result/bin/wye` pointing into it |
| Linux | The program, its icon at seven sizes and a desktop entry | `result/bin/wye`, `result/share/icons`, `result/share/applications` |

The version is the one `CMakeLists.txt` states. On Linux the package points the default fonts
at nixpkgs' DejaVu fonts, since NixOS has no `/usr/share/fonts`; a font set in the settings is
still looked for in the usual folders.

`packaging/nix/release.nix` is the same package built from a release tag on GitHub instead of
the checkout, the form nixpkgs takes. It overrides only the sources and the version of
`package.nix`, so the two build and install alike:

```sh
nix-build -E 'with import <nixpkgs> {}; callPackage ./packaging/nix/release.nix {}'
```

Its `version` and `hash` name the tag `v0.9.3`; a new release changes both (build once with
`hash = lib.fakeHash` and Nix prints the right one).

The language servers Wye downloads by itself land in its configuration folder as with any
other build. On NixOS a downloaded program built for other Linux systems may not run; install
the server with Nix and Wye finds it on the `PATH`.

## Make targets

Each build goes to its own folder under `build/`. A target configures its folder the first
time it runs.

### Builds

| Command | What it does | Output |
| --- | --- | --- |
| `make` (same as `make debug`) | Debug build with AddressSanitizer and UndefinedBehaviorSanitizer; links `compile_commands.json` at the root | `build/debug` |
| `make release` | Optimised build (`RelWithDebInfo`), no sanitizers. This is the one to use day to day | `build/release/wye` |
| `make run FILE=path` | `make release`, then opens `path` (a file or a folder; default `.`) | |
| `make app` | macOS: `make release`, then the application bundle (see below) | `build/Wye.app` |
| `make bench` | `make release`, then the measures a change is compared by, on a copy of one of Wye's sources with a hidden window (needs a display): frame times while it is scrolled and while it is typed in, a file of 100,000 lines scrolled, the time to the first frame and the memory of one window and of three more. `BENCH_SECONDS=5` is how long each runs. The numbers are of this machine as busy as it is: compare two reports made on it, one after the other | `build/bench/report.txt` |
| `make tsan` | Debug build with ThreadSanitizer, headless | `build/tsan` |
| `make sanopt` | Optimised build with ASan and UBSan, headless, for long fuzz runs | `build/sanopt` |
| `make format` | Runs `clang-format -i` on every `.c` and `.h` under `src`, `tests` and `fuzz`. The tree is not formatted uniformly, so this rewrites many lines; to format only your change, use `git clang-format HEAD -- path...` | |
| `make format-check` | Fails if the lines changed since `BASE` (default `main`, uncommitted changes included) are not formatted, and prints how to fix them. CI runs it on every pull request and push with `clang-format` 23.1.8; use version 23 so the two agree | |
| `make werror` | The debug build with warnings as errors, as CI builds, in a folder of its own | `build/werror` |
| `make check` | Everything a change must pass, one after the other, stopping at the first failure: `make format-check`, `make werror`, `make test`, `make app-test` and every `make smoke-*` target. The application tests and the smoke targets need a display. The long runs (`fuzz`, `converge`, `properties`, `mutate`) and the checks against real programs (`lsp`, `dap`, `pg`, `docker`, `servers`) are not part of it | |
| `make clean` | Removes the whole `build/` folder and `compile_commands.json` | |

Add `WERROR=ON` to any build target to turn warnings into errors, as CI does:
`make WERROR=ON`. The value is passed to CMake only when a build folder is configured for the
first time; run `make clean` first if the folder already exists. `make werror` avoids that: it
keeps a debug build with `-Werror` in `build/werror`, configured once and then rebuilt only
where something changed.

### Tests

| Command | What it does | Needs |
| --- | --- | --- |
| `make test` | Builds `debug` and `tsan`, then runs the unit tests and a 3-second run of every fuzz target in both, as many at once as there are cores | Nothing else |
| `build/debug/wye_tests [filter]` | Only the unit tests whose name contains `filter` | A `make` first |
| `make fuzz` | Every fuzz target for `FUZZ_SECONDS` seconds each (default 30), on `build/sanopt` | Nothing else |
| `make converge DURATION=3600` | The long convergence run of the text buffer, 5 replicas, for `DURATION` seconds (default 3600) | Nothing else |
| `make properties PROP_SCALE=20` | Every property test (`wye_tests _prop_`) with `PROP_SCALE` times its cases (default 20), on `build/sanopt` | Nothing else |
| `make mutate SRC=file.c FILTER=words` | Mutation testing of `SRC`: each mutant is tested with `wye_tests FILTER`, in `build/mutate`; `MUTATE_ARGS` passes more options. See [property-and-mutation-tests.md](property-and-mutation-tests.md) | Python 3.8 or later |
| `make coverage` | Which lines the tests run, on `build/coverage` (clang's coverage, no sanitizers): the unit tests, then `make app-test` and every smoke target where the editor is built. `COVERAGE_SMOKES="smoke-db"` narrows the smoke targets; one that fails is said and left out. Writes `build/coverage/report.txt` (per file), `build/coverage/html/index.html` (per line) and `build/coverage/lcov.info`, which Wye shows beside the lines ([Code coverage](coverage.md); the project's `coverage` task runs it and loads the result) | clang, `llvm-cov` and `llvm-profdata` (through `xcrun` with Xcode) |
| `make collab-soak DURATION=600` | A relay, a host and three guests as separate processes, typing at each other for `DURATION` seconds | Nothing else |

The fuzz targets are `utf8`, `rope`, `ops`, `converge`, `editor`, `regex`, `json`, `diff`, `term`,
`syntax`, `lsp`, `snippets`, `preview`, `multi`, `dap`, `net`, `http`, `wasm`, `pg`, `sql`, `git`,
`telemetry`, `docker`, `voice`, `icons`, `thread`, `history`, `control`, `http_file`, `testresults`,
`spell`, `instance`, `encoding`, `a11y` (what a screen reader asks) and `dbus` (what the
accessibility bus sends on Linux), among others: the loop of `fuzz:` in the `Makefile` has them
all. Each is a program `build/sanopt/fuzz_NAME`. Run one with
`build/sanopt/fuzz_json --seconds 60`; a failure prints the line that reproduces it
(`--seed N --iters 1`).

### Application checks

These run the real editor, hidden, with a scripted input file from `tests/app/` and a
throwaway project and configuration folder under `build/`. Your own settings are never used.
They need a window server (a desktop session on macOS); they cannot run on a headless Linux
machine. Each prints `NAME: ok` at the end when it passes.

| Command | Covers |
| --- | --- |
| `make app-test` | The application tests, one behaviour per file in `tests/app/<area>/`, in parallel. `TESTS=words` filters by name, `TAGS=slow` selects by tag, `JOBS=n`, `ALL=1`. See [Application tests](testing.md) |
| `make smoke` | A tour of the editor and workspace features |
| `make smoke-lsp` | Language server features, against a scripted server |
| `make smoke-menus` | The menu bar, context menus, file commands, switching project |
| `make smoke-preview` | The image viewer, the Markdown preview and the SVG preview |
| `make smoke-hot-exit` | Wye killed with unsaved changes in a file and in an untitled tab: both back at the next start, again after a quit that asks nothing, and gone once the file is saved and the tab closed |
| `make smoke-windows` | Two windows on one project: a shared edit and one language server for both, a tab moved to a window of its own, `wye PATH` from a second command opening in the running Wye, every window back after a restart |
| `make smoke-a11y` | The panels toured with the tree a screen reader is given (`"screen_reader": "on"`): after each stop nothing that can be pressed or focused is without a name |
| `make smoke-keycast` | The keystrokes overlay: keys shown, toggled, faded, and its settings |
| `make smoke-tests` | Builds the Go module in a fresh cache before the timed checks. Runs tests from the gutter's ▶ and checks a failure, its excerpt, a rerun, the results list and coverage marks. Skips the check if `go` is missing |
| `make smoke-search` | A replacement across 20 files, reviewed in one tab |
| `make smoke-terminal` | A shell, `vi` and a task in the terminal panel, and a task whose coverage report is read |
| `make smoke-git` | Staging, commits and branches on a temporary repository |
| `make smoke-review` | A branch reviewed: files marked, a comment, the guide, an edit through it |
| `make smoke-compare` | `wye --diff` on two files: both layouts, an edit saved, the patch copied |
| `make smoke-share` | Two instances editing one file over a Unix socket |
| `make smoke-debug` | Breakpoints, stepping and variables, against a scripted debug adapter |
| `make smoke-gdb` | A board debugged through gdb, against a scripted gdb behind the real adapter |
| `make smoke-device` | A board on USB: the serial monitor and a flash, against a scripted board |
| `make smoke-notebook` | A notebook run in a kernel, against the scripted kernel `tests/fake_kernel.c`: cells run, an error, a line asked for, an interrupt, a picture, a restart; the outputs are then looked for in the saved file |
| `make smoke-remote` | Open Remote Project over a scripted `ssh` and in a scripted container, against `tests/fake_remote.c` and the real `wye-host --stdio` |
| `make smoke-collab` | Once the host sees the guest's first edit, the relay hangs up four times as both keep typing. The two copies must agree |
| `make smoke-agent` | A scripted model proposes a change to several files, accepted in parts |
| `make smoke-control` | A shell script (`tests/app/control.sh`) drives a running Wye with `wye ctl`: a thread in a worktree, waited for, its diff |
| `make smoke-browser` | The agent's browser, against the scripted browser `tests/fake_browser.c`: a thread asks about a site and opens a page, a shell script (`tests/app/browser.sh`) reads it, clicks, types and takes a picture with `wye ctl browser`, records a video that `record_check` reads back, lists and calls the tools through `wye ctl mcp`, and is refused a denied site |
| `make smoke-predict` | Edit predictions from a scripted local model |
| `make smoke-voice` | Dictation and spoken commands, from a scripted `whisper-server` and a WAV file |
| `make smoke-record` | Screen recording with the system's encoder: the window with a WAV file as its sound and a pause, then a tab; `record_check` reads both videos (a picture and a sound track each), then encodes 10 minutes with a pause, with the system's encoder and with `ffmpeg` where installed, and requires picture and sound to end within 100 ms of each other |
| `make smoke-ext` | An extension brings a language, a theme and a command |
| `make smoke-db` | The Database panel, a table and a SQL console, against a scripted server |
| `make smoke-containers` | The Containers tab against a scripted Docker serving 34 containers in 9 projects: the graph, a stop from the context menu, the detail, the logs, a removal declined |
| `make smoke-kube` | The Kubernetes tab against a scripted `kubectl` (`tests/fake_kube.c`): the graph by namespace, a change from a watch, the detail and its pods, logs and describe in a terminal, another context |
| `make screenshots` | macOS: takes the pictures of `documentation/screenshots/` again, from `tests/app/screenshots/*.wye`, `tests/app/readme/*.wye` and `tests/app/pictures.sh`. See [Application tests](testing.md) |

### Checks that need something outside the repository

| Command | What it does | Needs |
| --- | --- | --- |
| `make lsp` | Checks the language server client on Wye's own sources | `clangd` on the `PATH` |
| `make dap` | Checks the debugger on a program made to crash and on Wye's unit tests, then inspects the crash in the editor. It checks for `EXC_BAD_ACCESS` on macOS or `SIGSEGV` on Linux | `lldb-dap` (Xcode, or LLVM 18 and later), a window server and permission to debug local processes. On macOS a prompt may ask you to approve debugging |
| `make jupyter` | Checks the notebook's kernel client against a real ipykernel: the handshake, cells run, an interrupt and tables of NumPy, pandas and polars values where those are installed. `JUPYTER_PYTHON=/path/to/python` names an interpreter that has ipykernel; without it a virtual environment is made in `build/jupyter/venv` and ipykernel installed there | `python3`; the network when the environment has to be made |
| `make browser` | Checks the agent's browser against a real one, on pages of `tests/data/browser/site` served on this machine: a page opened and read, a click, a form filled with its password masked, a picture, the screencast, a request to another site refused. `BROWSER=/path/to/program` names the browser; without it the first one found runs. Not part of CI | Chrome, Chromium, Edge or Brave installed |
| `make pg` | Checks data sources against a real PostgreSQL started for the run, in `build/pg/cluster`; takes a little over a minute | `initdb`, `pg_ctl` and `postgres` on the `PATH` |
| `make sqlite` | Checks SQLite data sources through the real `sqlite3` program, on a database made in `build/sqlite`: the catalog, table pages, values, a rollback, a cancel, read-only and safe mode | `sqlite3` 3.37 or later on the `PATH` (macOS has it) |
| `make docker` | Brings up a throwaway Compose project (Postgres, Redis, RabbitMQ, Nginx and two services, `tests/docker/compose.yml`) as `wye-docker-check`, checks the links and the stats the Containers tab's engine finds, then takes it down; pulls the images the first time | Docker running, the `docker` program, network the first time |
| `make servers` | Downloads every language server Wye knows into `build/servers` (about 600 MB) and checks that each starts | Network |
| `make predict MODEL=sweep-1.5b` | Runs the edit prediction cases of `tests/data/predict/cases` against a real model; downloads `llama-server` and the model into `build/predict` (1.5 GB, or 5.1 GB for `MODEL=zeta-2.1`) | Network |

`make predict` also takes `PREDICT_DATA=folder` (where downloads go) and
`LLAMA_SERVER=path` (a `llama-server` that is already installed).

### The jobs of CI, on your machine

CI is `.github/workflows/ci.yml`. No command runs it whole on your machine, but each job can be
run closely.

| Job of CI | On your machine | Needs |
| --- | --- | --- |
| Linux clang, Linux gcc | `make ci-linux` | Docker running |
| macOS | `make check`, then the two release builds below | macOS, a display |
| Format | `make format-check BASE=commit` | `clang-format` 23 |
| Fuzz (libFuzzer) | `make fuzz` runs the same targets with the bundled driver, not libFuzzer | Nothing else |
| Convergence (nightly) | `make converge DURATION=2700` | Nothing else |

`make ci-linux` builds an image of Ubuntu 24.04, the system of the runner, from
`packaging/ci/Dockerfile` (named `wye-ci-linux`; the first time needs the network), and runs
`make test` in it twice: with clang and warnings as errors, then with gcc, as the two Linux
jobs do. Your working tree is mounted in the container, so it tests what you have now,
uncommitted changes included. Each compiler keeps its build in `build/ci-linux/clang` or
`build/ci-linux/gcc`: your own builds are not touched, and a second run rebuilds only what
changed. A compiler that fails does not stop the other; the last line names those that failed.

```sh
make ci-linux              # both compilers
make ci-linux CI_CC=gcc    # one of them
make ci-linux-shell        # a shell in the container, on the clang build (CI_CC=gcc for the other)
```

In the shell the repository is `/src` and the build is `/src/build`, so the usual commands
work: `build/debug/wye_tests filter`, `make test`, `make fuzz`.

The macOS job also builds the release application twice, the second time with the OpenGL
renderer, which nothing else compiles on macOS:

```sh
cmake --preset release -DWYE_APP=ON -DWYE_WERROR=ON && cmake --build build/release
cmake --preset release -B build/opengl -DWYE_APP=ON -DWYE_WERROR=ON -DWYE_RENDERER=OPENGL
cmake --build build/opengl --target wye
```

The Format job compares with the base of the pull request, or with the commit before the push:
give that commit as `BASE`. What these runs do not reproduce is under [Limits](#limits).

## CMake presets

The presets are in `CMakePresets.json`. All use Ninja.

| Preset | Folder | Build type | Sanitizers | Editor window |
| --- | --- | --- | --- | --- |
| `debug` | `build/debug` | Debug | address, undefined | when the libraries are found |
| `tsan` | `build/tsan` | Debug | thread | no |
| `sanopt` | `build/sanopt` | RelWithDebInfo | address, undefined | no |
| `release` | `build/release` | RelWithDebInfo | none | when the libraries are found |
| `fuzz` | `build/fuzz` | RelWithDebInfo | address, undefined, and libFuzzer | no |
| `coverage` | `build/coverage` | Debug | none (clang's coverage instead) | when the libraries are found |

The `fuzz` preset needs upstream clang; Apple's clang has no libFuzzer. There is no `make`
target for it:

```sh
cmake --preset fuzz && cmake --build build/fuzz
```

Without it, the fuzz targets are built with a small driver of their own that feeds them
random input, which is what `make test` and `make fuzz` use.

To build a single target: `cmake --build build/debug --target wye_tests`.

## CMake options

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| `WYE_SANITIZE` | A list for `-fsanitize=`, for example `address,undefined` or `thread` | empty | Builds with those sanitizers; any report stops the program |
| `WYE_WERROR` | `ON`, `OFF` | `OFF` | Warnings are errors |
| `WYE_COVERAGE` | `ON`, `OFF` | `OFF` | Records which lines run (clang's `-fprofile-instr-generate -fcoverage-mapping`), for `make coverage`; the vendored code is left out |
| `WYE_LIBFUZZER` | `ON`, `OFF` | `OFF` | Links the fuzz targets with libFuzzer (needs upstream clang) |
| `WYE_APP` | `AUTO`, `ON`, `OFF` | `AUTO` | `AUTO` builds the editor when SDL3, FreeType, HarfBuzz and (for an OpenGL build) OpenGL are found; `ON` fails without them; `OFF` never builds it |
| `WYE_RENDERER` | `AUTO`, `METAL`, `OPENGL` | `AUTO` | What the editor draws with. `AUTO` is Metal on macOS and OpenGL elsewhere. `OPENGL` also works on macOS; `METAL` only there |

`CMAKE_BUILD_TYPE` defaults to `Debug` when it is not set. A build with a `Rel*` build type
and no sanitizers calls itself a release build in `wye --version`; any other build calls
itself a debug build.

## What gets built

| Program | What it is |
| --- | --- |
| `wye` | The editor (only with the graphics libraries) |
| `wye-relay` | The relay server for collaboration; see [Command line](command-line.md) |
| `wye-host` | Shares a folder without a window; see [Command line](command-line.md) |
| `wye_tests` | The unit tests |
| `fuzz_*` | One program per fuzz target |
| `fake_*`, `*_check`, `collab_soak` | Stand-ins and checks used by the targets above |

## The macOS application

`make app` builds `build/Wye.app`. It draws the icon at every size the icon set needs (the
editor draws its own logo: `wye --write-icon PATH SIZE`), copies the release `wye` and
`packaging/macos/Info.plist` into the bundle, writes the version of the build into it
(`CFBundleShortVersionString` and `CFBundleVersion`, both the version `wye --version` prints;
the numbers in `packaging/macos/Info.plist` are not used), and signs the whole bundle with an
ad-hoc signature. That signature is what lets macOS show Wye's notifications: without it the
system does not know the program as `dev.wye.editor` and refuses them. It is not a Developer ID
signature: Gatekeeper still warns about a copy downloaded from elsewhere.
The bundle needs macOS 12 or later. Open it, or drag it to `/Applications` or the Dock.

Started from the Dock or the Finder, Wye has no project folder: it opens with an empty
window, and File > Open Folder… picks one.

## Limits

- The menu bar exists on macOS only. On other systems the same commands are reached through
  the command palette and the keys; see [Commands and menus](commands-and-menus.md).
- Linux builds and tests the headless modules in CI; the editor window on Linux is not
  checked by CI.
- `make ci-linux` is close to the Linux jobs of CI, not identical. The container has the
  processor of your machine (arm64 on Apple silicon; the runners are x86-64), the versions of
  clang, gcc and CMake that Ubuntu 24.04 packages, which the runner's image may have replaced
  with newer ones, and none of the other programs a runner has installed. Where the kernel
  randomises addresses with more than 28 bits, the container runs without address
  randomisation, while CI lowers the setting on its runner. It runs with seccomp off, as your
  user. The libFuzzer job is not run by it.
- The macOS job runs on a runner with its own versions of Xcode and of the Homebrew packages;
  yours may differ.
- The Nix package is not built by CI. There is no `flake.nix`: use `default.nix`, or call
  `packaging/nix/package.nix` from a flake of your own. `wye --version` in a Nix build names
  the commit `unknown`, since the source it builds has no `.git`; `wye-relay` and `wye-host`
  are not in the package.
