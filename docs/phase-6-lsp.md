# Phase 6: language servers

Wye talks to language servers: completion, diagnostics, navigation, rename, formatting and
hints come from clangd, rust-analyzer and the like. The client is written by hand and headless
(`src/language/lsp*.c`); what shows on screen is in `src/app/assist.c`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): completion, diagnostics and rename work with
clangd on Wye's own code. **Met.** `make lsp` checks it with the installed clangd (Apple clangd
21) on `src/text/rope.c`:

| Check | Result |
| --- | --- |
| Completion after typing `rope_cl` | `rope_clip` and `rope_clone` |
| Diagnostics | an error appears about 70 ms after it is typed, and goes when it is fixed |
| Rename `rope_clone` | every use in the sources and tests, each edit verified to land on the old name |
| Hover, signature, definition, symbols, semantic tokens, hints, formatting | all answered, a few ms each |

Rename needs clangd's index of the project. Right after the first start it is incomplete, and
clangd then renames only what it knows; the status bar shows the indexing progress.

## Using it

Nothing to set up: the first time a file needs a language server, Wye finds it or downloads it
(see [Getting the servers](#getting-the-servers)). clangd also needs a `compile_commands.json`.

| Keys | Action |
| --- | --- |
| (typing), Ctrl+Space | Completion; Enter or Tab accepts, then Tab moves between placeholders |
| Cmd+I, or rest the mouse on a word | Hover: problems and documentation |
| Cmd+Shift+Space, or type `(` | Signature help, with the current parameter marked |
| F12, Cmd+click | Go to definition |
| Cmd+F12, Shift+F12 | Go to implementation, find references |
| Ctrl+- (Ctrl+Alt+- on Linux), Ctrl+Shift+- | Back and forward through the places jumped from |
| F2 | Rename |
| Cmd+. | Code actions |
| Alt+Shift+F | Format the document |
| F8, Shift+F8, Cmd+Shift+M | Next and previous problem; all problems |

From the palette only: go to type definition, language server symbols, toggle inlay hints,
restart language servers.

```jsonc
// settings.json
{
    "format_on_save": false,
    "inlay_hints": false,
    "semantic_highlighting": true,
    "download_language_servers": true,
    "languages": { "c": { "format_on_save": true } },
    "lsp": {
        "c": { "command": ["clangd", "--log=error", "--clang-tidy"] },
        "python": { "command": ["pylsp"], "settings": {} },
        "rust": { "enabled": false }
    }
}
```

`initialization_options` and
`settings` are passed to the server as they are. A server's error output goes to
`<config>/logs/<server>.log`.

## Getting the servers

`src/language/install.c` looks, in order, for a working copy in `PATH` (and Homebrew,
`~/.cargo/bin`, `~/.local/bin`, `~/go/bin`, the asdf and mise shims, ghcup, elan, opam), for one downloaded
earlier, and then downloads it. The status bar shows the progress.

| Language | Server | From | Also needs |
| --- | --- | --- | --- |
| C, C++ | clangd | GitHub (not for Linux on ARM: use the package manager) | |
| Rust | rust-analyzer | GitHub | a Rust toolchain |
| Elixir | Expert, the official server | GitHub | Elixir |
| Erlang | ELP, the build for the installed Erlang | GitHub | Erlang |
| Lua | lua-language-server | GitHub | |
| Clojure | clojure-lsp | GitHub | |
| LaTeX | texlab | GitHub | a TeX distribution, to build and for its diagnostics |
| Go, go.mod | gopls | not downloaded: `go install golang.org/x/tools/gopls@latest` | Go |
| Zig | zls | not downloaded: it must match the Zig in use | Zig |
| Ruby | ruby-lsp | not downloaded: `gem install ruby-lsp` | Ruby |
| R | languageserver | not downloaded: `install.packages("languageserver")` | R |
| Gleam, Roc | `gleam lsp`, `roc_language_server` | part of the language | |
| Dockerfile | dockerfile-language-server | npm | Node.js |
| CSS, JSON | VS Code's | npm | Node.js |
| Haskell | haskell-language-server | not downloaded: `ghcup install hls` | GHC |
| OCaml | ocamllsp | not downloaded: `opam install ocaml-lsp-server` | |
| Lean | `lake serve`, part of Lean | not downloaded: elan | a Lean toolchain |
| Python | pyright | npm | Node.js |
| TypeScript, JavaScript | the server built into TypeScript 7 | npm | Node.js |
| Bash | bash-language-server | npm | Node.js; shellcheck to report problems |

The idea is Zed's. What differs:

- **Checked before it runs.** Archives must match the SHA-256 published by GitHub or
  nodejs.org; without one they are not used. npm checks its own packages, and installs them
  without running their scripts.
- **Not the newest thing.** Nothing published in the last three days is used, dependencies
  included, so that a tampered release has time to be noticed.
- **Never waits for the network twice.** A downloaded server starts at once. Once a week Wye
  looks for a newer one in the background, for the next start. The last two versions are kept.
- **A copy in `PATH` must work**: rustup, for one, leaves a `rust-analyzer` there that only says
  it is not installed. On macOS the `/usr/bin` stubs are skipped without the developer tools.
- **Node.js** 22 or later is taken from the system (the program itself, not a version manager's
  shim, which would change with the project); otherwise the current LTS is downloaded.

Everything is in `~/.local/share/wye/servers` (or `$XDG_DATA_HOME/wye`), and can be deleted at
any time. `curl`, `tar`, `gzip` and `unzip` do the work. `"download_language_servers": false`
turns downloads off; a `command` in the settings replaces the server altogether.

**Trust.** rust-analyzer, Expert and ELP run code of the project just by being started in it
(build scripts, `mix.exs`), as do those of Haskell, OCaml, Lean,
Clojure, Go, Zig, Ruby, R, Gleam, Roc and LaTeX (a build runs what the document asks for), and so may a server set up by hand. They wait until the folder is
trusted. Wye asks once, with "Not now" preselected, and remembers the answer in
`<config>/trusted.json`; Help > Trust This Folder asks again.

**JSON.** Comments are errors in `.json`, but not in `.jsonc`, `tsconfig*.json` and the settings of
Wye, Zed and VS Code. Schemas named in a file (`$schema`) are used when they are local files; those
on the network are not fetched, so that opening a file never contacts an address written in it.

## Design

**Processes and streams.** `platform/process.c` starts the program in its own process group and
reports a failed `exec` as an error. `platform/channel.c` gives a pipe pair or a socket its own
thread with queues both ways, so the main thread never blocks on a slow server.

**Main thread.** `lsp_poll` runs once per loop: it reads messages, runs the callbacks of the
replies and sends what changed. Messages over 64 KB are parsed on the thread pool.

**Document sync.** The buffer's text-edit log is folded into a `Patch` (`text/patch.c`): the
separate regions that differ between the text the server has and the text now. They are sent
last one first, so each position refers to text that has not moved yet. A multi-cursor edit is
one message with one small change per cursor. Positions use UTF-8 columns when the server
offers them, UTF-16 otherwise.

**Versions.** The last eight versions sent are kept as snapshots. A diagnostic is turned into
anchors in the snapshot it was computed for, so it lands on the right text even when it arrives
late, and moves with it afterwards. Each request keeps its snapshot for the same reason.

**Crashes.** Pending requests are answered with an error, the diagnostics are cleared and the
server is restarted after 1, 2, 4... seconds; the documents are opened again with their current
text. After five crashes in three minutes Wye stops trying.

**Edits over several files** (rename, code actions) are checked in full before the first change:
if one file cannot be changed, none is. Files that were not open are shown together in a
"Changes" tab (a [multibuffer](phase-7-multibuffer.md)), unsaved, to be reviewed. Undo in any of them undoes the change in all of them; if one was
edited since, only the file in front is undone and the status bar says so. A rename is refused
when text changed while the server was working on it.

**Format on save.** The file is written once the formatter has answered, or after two seconds
without it. Quitting does not wait: files are then saved as they are.

**Semantic colors** are painted over the grammar's for names only (types, functions, macros,
members), which is what a grammar cannot tell. They move with edits until new ones arrive, a
quarter of a second after typing stops.

**Inlay hints** are the display map's inlay layer from phase 3, asked for the visible rows and a
margin around them.

## Verification

- `tests/fake_lsp.c` is a small language server the unit tests run as a real child process. It
  keeps each document by applying the changes it receives and rejects positions that are not
  exact. After 60 rounds of random edits with CJK and emoji its copy must equal the buffer, in
  UTF-8, UTF-16 and full-text mode.
- Also tested: diagnostics following text, replies that arrive after more typing,
  cancellation, rename over two documents, a crash with edits made while the server was down,
  a program that is not a language server, snippets, completion with several cursors.
- `fuzz_lsp`: framing, snippets and every reply parser on arbitrary input, and the patch
  against a plain replay of the edits.
- `make servers` downloads all seven servers and starts each on a small project with a mistake
  in it. On macOS six were ready within six seconds, download included for all but clangd,
  and reported the mistake (bash only starts: it leaves that to shellcheck). rust-analyzer
  starts, but the machine has no Rust toolchain set up, so its answer was not seen there.
  On Linux (Debian 13, ARM, no Node.js installed) pyright and TypeScript worked with the
  Node.js that Wye downloaded, and rust-analyzer started.
  lua-language-server and Lean (with a toolchain in a temporary folder) were tried the same way;
  so were those of Clojure, Dockerfile and CSS. Those of Haskell, OCaml, Go, Zig, Ruby, R, Gleam
  and Roc were not.
- Servers that only report problems when asked (TypeScript 7) are asked after each pause in
  typing; `fake_lsp --pull` tests it.
- `make smoke-lsp` drives the application with scripted input against the same server under
  ASan and UBSan, and compares the files it saves.
- Typing in a 50,000-line C file with clangd running (`--bench 8 --bench-type --bench-lsp`):
  mean 1.4 ms, max 5.4 ms, no frame over 8 ms; the same as without it. The benchmark covers
  document sync and diagnostics, not the completion menu.
- On Linux (Debian 13, container, virtual display) `make smoke-lsp` and `make smoke-share`
  pass too.
- A session with the real clangd was inspected through screenshots: completion, placeholders,
  hover, hints, underlines, rename.

## Limits

- ELP is chosen for the Erlang found outside any project; a project on another major version
  may need `command` in the settings.
- There is no command to update servers at once: delete their folder.
- Changes that create, rename or delete files are refused.
- Semantic colors stop at 400 KB, language servers at 16 MB.
- Hover and completion documentation are laid out from Markdown (headings, emphasis, code, lists, tables, links by their text); the pointer can move onto a hover and the wheel scrolls it. Links cannot be followed and code is not highlighted. Signature help stays plain text.
- One server per language, and one project folder per server.
- Snippet transformations are ignored, and tab stops only work with a single cursor.
