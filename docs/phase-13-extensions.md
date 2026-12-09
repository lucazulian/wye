# Phase 13: extensions

An extension is a folder that adds languages, themes and commands to Wye while it runs. Commands
are WebAssembly, run by an interpreter written for this (`src/ext/wasm.c`); what an extension is
and how it is installed is in `src/ext/extension.c`, both headless. The panel, the menus and the
rest of what shows are in `src/app/extensions.c`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): support for a new language can be added without
recompiling Wye. **Met.** `make smoke-ext` starts Wye with an empty configuration folder, opens
`notes.quill` (plain text, no colors), installs an extension from a folder, and the open file
becomes the language `quill`, colored by the extension's grammar and queries, in the extension's
theme. It then runs the extension's commands from the palette, from two menus and by their
shortcut, saves the file through the language server the extension names (a scripted one,
`tests/fake_lsp.c`, which strips the spaces at line ends), compares the file, and removes the
extension, after which the file is plain text again. The grammar in that test is the
JSON one built under another name: writing a grammar for a language of one's own is tree-sitter's
business, and was not part of this.

## Using it

| Where | What |
| --- | --- |
| Wye > Extensions > Show Extensions | The panel: what is installed and what each brings |
| Wye > Extensions > Install Extension from Folder… | Choose the folder that holds `extension.json` |
| Wye > Extensions > Reload Extensions | Read them all again, after editing one in place |
| In the panel: Up, Down; Cmd+Backspace, or the right button | Choose one; move it to the Trash |
| Command palette | Every command, as "Extension: Title" |

Installing copies the folder to `<config>/extensions/<id>/`; installing again replaces the copy
and moves the old one to the Trash. An extension that brings a grammar or names a language
server asks first, once: those two are programs that run as Wye does, with no sandbox. Themes are
chosen by name, `"theme": "example-dusk"` in settings.json; a language's server and options can
be overridden there like any other (`"lsp": { "quill": { ... } }`, `"languages": { "quill": ...
}`). The action `install-extension:<folder>` installs without the dialog.

### Writing one

[`extensions/example/`](../extensions/example) is a complete one: three commands in C, a theme,
a language without a grammar. The manifest, JSON with comments:

```jsonc
{
    "id": "quill",                  // a-z, 0-9, "-": the name of its folder and of its actions
    "name": "Quill", "version": "0.1.0", "description": "…",
    "languages": [ {
        "name": "quill", "extensions": ["quill"], "filenames": ["Quillfile"],
        "grammar": "grammar/quill", // quill.dylib on macOS, quill.so elsewhere; exports
                                    // tree_sitter_quill, or what "symbol" says
        "queries": "queries",       // highlights.scm, injections.scm, folds.scm, indents.scm, outline.scm
        "tab_width": 4, "indent_width": 2, "use_tabs": false,
        "line_comment": "//", "block_comment": ["/*", "*/"],   // for Toggle Comment
        "lsp": { "command": ["quill-language-server", "--stdio"] }
    } ],
    "themes": [ { "name": "quill-night", "path": "themes/night.json" } ],
    "module": "commands.wasm",
    "commands": [
        { "id": "uppercase", "title": "Uppercase", "keys": "ctrl-alt-u", "menu": "Edit" },
        { "id": "sort-lines", "title": "Sort Lines", "menu": "Quill" },       // a menu of its own
        { "id": "count", "title": "Count Words", "function": "count_words", "menu": "Extensions" }
    ]
}
```

A command is the action `ext:<id>.<command>`, so it can be bound in keymap.json. `"keys"` is
only a default: it is ignored when the keys already do something. `"menu"` names a menu of the
bar (the item is added at its end), a new menu, or `"Extensions"` for Wye > Extensions.

A command is a function of the module, with no arguments and no result, exported under the
command's id (`sort-lines` is `sort_lines`) or under `"function"`. [`extensions/wye.h`](../extensions/wye.h)
declares what it can call, all imports of the module `wye`:

| Function | |
| --- | --- |
| `text_len()`, `text_read(offset, to, len)` | The active file's text, UTF-8 |
| `path(to, cap)`, `language(to, cap)` | Its path and the name of its language |
| `selection_count()`, `selection_start(i)`, `selection_end(i)` | The selections, the primary one first |
| `replace(start, end, text, len)` | Asks for a change; 1 when taken |
| `message(text, len)`, `log(text, len)` | A line in the status bar; a line on Wye's standard error |

The command sees the text as it was when it started. Its changes all refer to that text, must not
overlap, and are applied together when it returns: one undo step. If it fails, nothing changes.
`example/build.sh` compiles C with a clang that has the wasm32 target; the built module is kept in
the repository, so building Wye needs no such compiler.

## Design

- **The interpreter** decodes a module, validates all of it, and only then runs anything. While
  validating, each function becomes an array of fixed-size instructions with its branches
  resolved, so the loop that runs them has no control stack and checks only what depends on
  values: addresses, divisors, table entries, the depth of calls, fuel. It runs WebAssembly 1.0
  plus what clang emits by default: sign extension, saturating conversions, multiple results,
  `memory.copy`, `memory.fill`, `memory.init`, `data.drop`.
- **The sandbox** is what the interpreter does not have. A module can only import the ten
  functions above; it has 16 MiB of memory, 500 nested calls, 64 Ki values, and 100 million
  instructions per command (large memory fills and copies are charged by size). Past any of them
  it stops with a message in the status bar, and the editor goes on.
- **A fresh instance for every command.** Nothing is kept between runs, so a command cannot leak
  or be left in a bad state by one that failed. It costs a memory allocation per run.
- **Edits are collected, then applied.** The host checks each one (inside the text, between
  characters, valid UTF-8), sorts them, joins the ones that touch, refuses the lot if two overlap,
  and hands the editor one list. This differs from the brief, which had the module export an
  allocator for the host to pass strings: here the module passes its own buffers and the host
  never calls back into it, so there is no re-entrancy to get wrong.
- **The manifest is checked before anything is touched**: ids and names against a small alphabet
  (they become folder names, action names, symbol names), every length, every path (relative, no
  `..`). When a file is opened, its real path must still be inside the extension's folder, so a
  link cannot lead out. Installing copies plain files only (no links, no hidden files, 64 MiB and
  2000 files at most) into a folder beside the target, then renames it into place.
- **Languages** go into the registry Wye already had for grammars in shared libraries
  (`registry_add`, which `registry_load_dir` now uses too). Removing an extension retires its
  languages instead of unloading them: syntax trees and background parses that still use the
  grammar finish safely, and the library stays loaded until Wye exits. Lookups in the registry
  now take its lock, since languages come and go while parses run.
- **Language servers** of extensions are put in front of the `"lsp"` settings, which are applied
  on top. Like any server Wye does not know, they start only in a trusted project.
- **Reload** unloads everything, loads it again, gives a new syntax tree to open files whose
  language came or went, and reads settings, keymap and menus again.

## Verification

- `tests/test_ext.c`, 19 tests. The interpreter: every arithmetic, comparison and conversion
  instruction of the four types at its edges (wrapping, division traps, shifts past the width,
  NaN and signed zero in min/max, rounding to even, every trapping and saturating truncation at
  both ends of its range); control flow, branch tables, multiple results; loads and stores of
  every width at the last valid address and one past it; bulk memory and data segments; direct,
  recursive and indirect calls with each way they can fail; fuel and every limit; imports,
  missing and mistyped; some 40 invalid modules, each refused. Manifests: a full one, and about
  35 bad ones (ids, paths that escape, duplicates, lengths). The command API through a fake
  editor, with the example's real module and with modules assembled for the purpose: refused
  edits, overlapping edits, a pointer outside the memory, a command that never returns. Loading
  and installing: missing files, a module with an unknown import, links that leave the folder,
  hidden files, a second installation, a grammar and a language server command each refused
  unless allowed.
- `fuzz/fuzz_wasm.c`: arbitrary bytes as a module; modules assembled from the input to be valid,
  which must be accepted, run twice with the same outcome inside their limits, and run as an
  extension's command against a host that asserts on every edit it is given; the same modules
  with a few bits flipped; manifests from bytes and from pieces. Clean for 60 seconds under
  ASan and UBSan (see the report of the phase for the count). The assembler it uses,
  `fuzz/wasm_build.h`, is also what the tests build their modules with.
- `make smoke-ext`, above. It checks the language and the number of colored spans through a new
  script command, `dump-syntax`, and answers both questions the person is asked: the native code
  at installation, and the trust in the folder that an unknown language server needs.
- Looked at once: the panel with one extension installed.

## Limits

- Not WebAssembly: threads, SIMD, reference types and tables other than one table of functions,
  exceptions, tail calls, 64-bit memory, imported memories, tables and globals. A module that
  uses them is refused when loaded, with the offset.
- The interpreter is a plain loop over instructions, tens of millions a second in a release
  build. A command runs on the main thread: one that uses its whole budget freezes the window
  for a second or more before it is stopped.
- Commands see one document, the active file, and cannot move the cursor, open files, ask the
  person anything or run when a file is saved. No command runs in a list of excerpts.
- A command cannot keep state between runs.
- A grammar and a language server command are native: the confirmation at installation is the
  only gate, and a folder copied by hand into `<config>/extensions` is not asked about at all.
- A grammar's library is not unloaded. After removing or updating an extension, the new library
  of the same path may only be taken at the next start.
- No registry and no network: extensions come from a folder. No versions are compared, no
  dependencies between extensions, no way to disable one without removing it.
- When two extensions bring a language for the same file extension, or a theme of the same name,
  the one whose id sorts later wins for languages and the first for themes; nothing says so.
- An extension's theme is not reloaded when its file changes: Reload Extensions.
- Extension menus were checked on macOS only. Where there is no menu bar the commands are in the
  palette.
- Built and tested with Apple clang on macOS. The headless part is written to be portable but
  was not compiled with gcc or on Linux here.
