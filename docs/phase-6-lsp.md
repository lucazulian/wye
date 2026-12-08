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

Nothing to set up when the server is installed and found in `PATH`, or in the usual folders
(Homebrew, `~/.cargo/bin`, `~/.local/bin`, `~/go/bin`, the asdf and mise shims). clangd needs a `compile_commands.json`.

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
    "languages": { "c": { "format_on_save": true } },
    "lsp": {
        "c": { "command": ["clangd", "--log=error", "--clang-tidy"] },
        "python": { "command": ["pylsp"], "settings": {} },
        "rust": { "enabled": false }
    }
}
```

Known by default: clangd (C, C++), rust-analyzer, pyright, typescript-language-server (also for
JavaScript), bash-language-server, elixir-ls and ELP (`elp server`, for Erlang). Only clangd
has been tried. `initialization_options` and
`settings` are passed to the server as they are. A server's error output goes to
`<config>/logs/<server>.log`.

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
if one file cannot be changed, none is. Files that were not open are opened in background tabs,
unsaved, to be reviewed. Undo in any of them undoes the change in all of them; if one was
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

- Opening a project starts its language server. rust-analyzer runs a project's build scripts,
  so opening untrusted code with it runs that code. There is no "trusted folder" question yet.
- Changes that create, rename or delete files are refused.
- Semantic colors stop at 400 KB, language servers at 16 MB.
- Hover and documentation are shown as plain text; long ones are cut at 14 lines.
- A change spanning many files opens that many tabs until the multibuffer of phase 7.
- One server per language, and one project folder per server.
- Snippet transformations are ignored, and tab stops only work with a single cursor.
