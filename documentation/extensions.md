# Extensions

An extension is a folder that adds things to Wye while it runs, without rebuilding Wye:

- **languages**: file types, indentation, comment markers, and optionally a tree-sitter grammar,
  highlighting and other queries, and a language server;
- **themes** and **icon themes**;
- **commands**: small programs compiled to WebAssembly, run by Wye's own interpreter in a
  sandbox. They appear in the command palette, in menus and on keys.

There is no registry and no network: extensions are installed from a folder on your disk.

Keys are written for macOS. On Linux, Cmd is Control.

## Using it

### Installing an extension

1. Choose **Wye > Extensions > Install Extension from Folder…**.
2. Choose the folder that holds `extension.json`.

Wye checks the extension, copies the folder to `<config>/extensions/<id>/` and loads it at once.
The Extensions panel opens with the new extension selected. Installing an extension that is
already installed replaces it, and moves the previous copy to the Trash; the status bar says
from which version to which ("updated quill from 0.1.0 to 0.2.0"), and says so when the new one
is older.

The action `install-extension:PATH` installs from PATH without the folder dialog (a relative
PATH is in the project's folder), for example from a script or a key binding:

```json
[ { "bindings": { "alt-cmd-e": "install-extension:/Users/me/code/my-extension" } } ]
```

The configuration folder `<config>` is `$WYE_CONFIG_DIR`, else `$XDG_CONFIG_HOME/wye`, else
`~/.config/wye` (see [settings.md](settings.md)).

### Installing from a registry

A registry is a list of extensions, with their versions and where to download each, that you or
your team publish: an `index.json` on a web server (https only), or a file on disk. Name it in
`settings.json`:

```jsonc
{
    // https://, file:// or a path (from the project's folder when relative). Default: "" (none).
    "extension_registry": "https://extensions.example.com/wye/index.json",
}
```

Then:

- **Wye > Extensions > Browse Registry…** lists what the registry offers: the name and the
  version, then whether it is installed (and an update is available), whether it brings native
  code, and the description. Choose one to install it.
- **Wye > Extensions > Check for Updates** compares the installed extensions with the registry
  and says which have a newer version; the panel marks them "update: VERSION".
- **Update Extension** (Wye > Extensions, or the panel's context menu) reads the registry again
  and installs the newer version of the selected extension.

Installing from the registry downloads the archive, checks its SHA-256 against the index, checks
that it holds only files and folders inside its own folder (no links, no absolute paths, no
`..`), unpacks it, checks that its `extension.json` has the id and the version the index lists,
and then installs it as a folder is installed: native code still asks first.

The index:

```jsonc
{
    "extensions": [
        {
            "id": "quill",                       // as in its extension.json
            "name": "Quill",
            "version": "0.2.0",                  // as in its extension.json
            "description": "The Quill language.",
            // https://, file://, a path, or a name beside the index.
            "archive": "quill-0.2.0.tar.gz",
            // shasum -a 256 quill-0.2.0.tar.gz
            "sha256": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
            "native": false                      // it brings a grammar or a language server
        }
    ]
}
```

The archive is a `.tar.gz` of the extension's folder: `tar -czf quill-0.2.0.tar.gz quill`, with
`extension.json` at its top or in its one folder. An entry of the wrong shape (an id that is not
one, a version that is not a version, a digest that is not 64 lowercase hexadecimal digits) is
left out; for an id listed twice, the higher version is offered. Versions compare as semantic
versions: `1.10.0` after `1.9.2`, `1.0.0-rc.1` before `1.0.0`.

### Turning an extension off

**Turn Extension Off or On** (Wye > Extensions, or the panel's context menu) turns the selected
extension off without removing it: it stays in the panel, marked "off", and its languages,
themes and commands go until it is turned on again. Which extensions are off is kept in
`<config>/extensions.json`.

### Native code asks first

An extension that brings a **grammar** (a shared library) or names a **language server** (a
program) brings native code that runs as Wye does, with no sandbox. Installing such an extension
asks once:

> "ID" brings native code (a grammar or a language server), not sandboxed. Install it?

Answer **Install** or **Cancel**. Themes, languages without a grammar and WebAssembly commands
do not ask.

A language server named by an extension is a server Wye does not know, so in addition it starts
only in a folder you have trusted (Trust This Folder; see
[language-servers.md](language-servers.md)).

### The Extensions panel

Open it with **Wye > Extensions > Show Extensions**, or the action `extensions`. It lists the
installed extensions, each with what it brings ("Languages: …", "Themes: …", "Commands: …",
with the commands' keys). An extension that failed to load stays in the list with the reason.

| Key or click | What it does |
| --- | --- |
| Up, Down | Select an extension |
| Click | Select an extension |
| Cmd+Backspace | Remove the selected extension: asks, then moves its folder to the Trash |
| Right click | Turn Extension Off or On, Update Extension, Remove Extension; Browse Registry…, Check for Updates; Reload Extensions, Install Extension from Folder… |

Each extension shows its version, "off" when it is turned off, and "update: VERSION" when the
registry has a newer one.

### Using what an extension brings

- **Languages**: files whose extension or name the language lists open in it. Its settings can
  be overridden in `settings.json` like those of a built-in language:
  `"languages": { "quill": { "tab_width": 2 } }`, and its server with
  `"lsp": { "quill": { ... } }` (see [languages.md](languages.md) and
  [language-servers.md](language-servers.md)).
- **Themes**: they are in the list of View > Theme…, marked `extension`, and an icon theme in
  that of View > Icon Theme…; or choose one by name, `"theme": "example-dusk"` in
  `settings.json` (see [themes.md](themes.md)).
- **Commands**: in the command palette as "Extension name: Title", in the menu the extension
  asked for, and on its key if it set one. Each command is the action
  `ext:<extension id>.<command id>`, so it can be bound in `keymap.json`:

  ```json
  [ { "context": "editor", "bindings": { "alt-cmd-u": "ext:example.uppercase" } } ]
  ```

### Actions and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `extensions` | | Wye > Extensions > Show Extensions | Show or hide the Extensions panel |
| `install-extension` | | Wye > Extensions > Install Extension from Folder… | Choose a folder and install it |
| `install-extension:PATH` | | | Install from PATH, without the dialog |
| `reload-extensions` | | Wye > Extensions > Reload Extensions | Read every extension again |
| `browse-extensions` | | Wye > Extensions > Browse Registry… | Install an extension from the registry |
| `check-extension-updates` | | Wye > Extensions > Check for Updates | Say which installed extensions the registry has newer |
| `update-extension` | | Wye > Extensions > Update Extension; panel context menu | Install the registry's newer version of the selected extension |
| `toggle-extension` | | Wye > Extensions > Turn Extension Off or On; panel context menu | Turn the selected extension off, or on again |
| `remove-extension` | Cmd+Backspace (panel) | Panel context menu: Remove Extension | Move the selected extension to the Trash |
| `extension-next` | Down (panel) | | Select the next extension |
| `extension-previous` | Up (panel) | | Select the previous extension |
| `ext:<id>.<command>` | set by the extension | set by the extension | Run an extension's command |

Commands that an extension puts in Wye > Extensions are listed in that submenu, after Reload
Extensions.

## Writing an extension

This section walks through writing an extension from scratch. The complete working example is
`extensions/example/` in Wye's source: three commands in C, a theme, and a language without a
grammar.

### 1. The folder

```
my-extension/
  extension.json          the manifest (required)
  commands.wasm           the WebAssembly module, if there are commands
  commands.c              its source (not needed by Wye; kept for you)
  themes/
    night.json            a theme
  grammar/
    quill.dylib           a tree-sitter grammar: .dylib on macOS, .so on Linux
  queries/
    highlights.scm        tree-sitter queries for the language
    folds.scm
    ...
```

Only `extension.json` is required; the rest depends on what the manifest names. Every path in the
manifest is relative to the folder, and must stay inside it (no leading `/`, no `.` or `..`
parts, no backslash, at most 200 bytes). A file opened through a symbolic link must still be
inside the folder.

When installing, Wye copies plain files only. Files and folders whose names start with `.` are
skipped. A symbolic link or a special file stops the installation. The folder may hold at most
2000 files, 64 MiB in all, nested at most 12 levels deep.

### 2. The manifest, `extension.json`

JSON with comments and trailing commas allowed, at most 1 MiB.

```jsonc
{
    "id": "quill",
    "name": "Quill",
    "version": "0.1.0",
    "description": "The Quill language, a theme and three commands.",
    "languages": [
        {
            "name": "quill",
            "extensions": ["quill"],
            "filenames": ["Quillfile"],
            "grammar": "grammar/quill",
            "symbol": "tree_sitter_quill",
            "queries": "queries",
            "tab_width": 4,
            "indent_width": 2,
            "use_tabs": false,
            "line_comment": "//",
            "block_comment": ["/*", "*/"],
            "lsp": { "command": ["quill-language-server", "--stdio"] },
        },
    ],
    "themes": [
        { "name": "quill-night", "path": "themes/night.json" },
    ],
    "module": "commands.wasm",
    "commands": [
        { "id": "uppercase", "title": "Uppercase", "keys": "ctrl-alt-u", "menu": "Edit" },
        { "id": "sort-lines", "title": "Sort Lines", "menu": "Quill" },
        { "id": "count", "title": "Count Words", "function": "count_words", "menu": "Extensions" },
    ],
}
```

Top-level keys:

| Key | Required | Meaning |
| --- | --- | --- |
| `id` | yes | 1 to 24 characters of `a-z`, `0-9` and `-`, not starting with `-`. It is the name of the installed folder and part of every command's action name. The folder of an installed extension must have this name |
| `name` | no | Shown in the panel and the palette, one line, at most 60 bytes. Default: the `id` |
| `version` | no | One line, at most 32 bytes. Shown only; no versions are compared |
| `description` | no | One line, at most 300 bytes |
| `languages` | no | A list of languages, at most 32 |
| `themes` | no | A list of themes, at most 64 |
| `icon_themes` | no | A list of icon themes, at most 16: each a `name` (letters, digits, spaces, `.`, `-` and `_`, at most 48, not `wye`) and the `path` of its file |
| `module` | with commands or search providers | The path of the WebAssembly module, at most 16 MiB. Required when there are commands or search providers |
| `commands` | no | A list of commands, at most 200 |
| `search_providers` | no | A list of search services for Wye Agent's `web_search` tool: see [Search providers](#search-providers) |

Keys of a language:

| Key | Required | Meaning |
| --- | --- | --- |
| `name` | yes | 1 to 31 characters of `a-z`, `0-9` and `_`. The name used in settings (`"languages"`, `"lsp"`) and shown in the status bar. Each name once per extension |
| `extensions` | no | File extensions without the dot, at most 64, each at most 64 bytes and without `/` |
| `filenames` | no | Whole file names (`Quillfile`), same limits |
| `grammar` | no | Path of a compiled tree-sitter grammar **without** its suffix; Wye adds `.dylib` on macOS and `.so` elsewhere. Native code |
| `symbol` | no | The grammar's entry function. Default: `tree_sitter_<name>`. Letters, digits and `_`, at most 64 |
| `queries` | no | A folder of query files (see below). It must exist |
| `tab_width` | no | 1..16 (clamped) |
| `indent_width` | no | 1..16 (clamped) |
| `use_tabs` | no | `true` or `false` |
| `line_comment` | no | The marker of Toggle Comment, 1 to 7 bytes, one line |
| `block_comment` | no | `[open, close]` for Toggle Block Comment, each 1 to 7 bytes |
| `lsp` | no | `{ "command": [program, arguments...] }`: 1 to 32 strings, the first not empty. Native code |

Keys of a theme:

| Key | Required | Meaning |
| --- | --- | --- |
| `name` | yes | The name typed in `"theme"`. 1 to 48 of letters, digits, spaces, `-` and `_`. Not the name of a built-in theme (`wye-dark`, `wye-light`, `catppuccin-mocha`... see [Themes](themes.md#built-in-themes)). Each name once per extension |
| `path` | yes | The theme file, at most 1 MiB, checked when the extension loads |

Keys of a command:

| Key | Required | Meaning |
| --- | --- | --- |
| `id` | yes | `a-z`, `0-9`, `-` and `_`, not starting with `-`, at most 40. `ext:<extension id>.<command id>` must fit in 47 characters. Each id once per extension |
| `title` | yes | Shown in the palette and menus, one line, at most 60 bytes |
| `function` | no | The name the module exports for it. Default: the id with `-` turned into `_` (`sort-lines` runs `sort_lines`) |
| `keys` | no | A default shortcut such as `ctrl-alt-u`, written as in `keymap.json`, at most 39 bytes, no spaces. Bound in the `editor` context, and **ignored when those keys already do something** |
| `menu` | no | Where the item goes: a menu of the bar (`File`, `Edit`, `View`...; added at its end), a new menu of that name, or `Extensions` (or `Wye`) for Wye > Extensions. At most 24 bytes, no `>`, not starting with `@` |

A manifest with any mistake is refused as a whole, with the reason. An installed extension that
fails to load appears in the panel in error.

### 3. Adding a language

**Without a grammar** a language only gives names to files and sets indentation and comment
markers, like the example's `todo` language:

```jsonc
"languages": [
    { "name": "todo", "extensions": ["todo"], "filenames": ["TODO"],
      "indent_width": 2, "use_tabs": false }
]
```

**With a grammar** it also gets syntax highlighting, folding, indentation, an outline and more.

1. Get or write a tree-sitter grammar. Its generated `src/parser.c` (and `src/scanner.c`, if
   it has one) are compiled into a shared library that exports `tree_sitter_<name>`, or the
   function named by `symbol`. Wye's own tests build one with CMake as a plain module library
   from `parser.c`. For example, on macOS:

   ```sh
   cc -shared -fPIC -O2 -I src src/parser.c src/scanner.c -o grammar/quill.dylib
   ```

   (`.so` on Linux). The grammar's ABI version must be between 13 and 15, the versions Wye's
   tree-sitter accepts; otherwise loading fails with "incompatible tree-sitter ABI version".
2. Put the query files in the `queries` folder. Wye reads these, each optional:

   | File | Used for |
   | --- | --- |
   | `highlights.scm` | Syntax colors |
   | `injections.scm` | Other languages inside this one |
   | `folds.scm` | Folding |
   | `indents.scm` | Automatic indentation |
   | `outline.scm` | The outline panel, breadcrumbs and symbols |
   | `runnables.scm` | Runnable regions |
   | `cells.scm` | The lines that start a code cell |
   | `locals.scm` | Names the file defines, for `#defined?` in the highlights |

   Wye's own queries, in `queries/<language>/` of its source, are examples of each.
3. Optionally name a language server with `lsp`. It starts in trusted folders only.

A language whose grammar cannot be loaded shows its error in the panel.

A language can also be added outside an extension, in `<config>/grammars/<name>/`; see
[languages.md](languages.md).

### 4. Adding a theme

A theme file has the same shape as a theme in `<config>/themes/` (see [themes.md](themes.md)).
What it leaves out comes from `wye-dark`. From the example:

```jsonc
// themes/dusk.json
{
    "name": "example-dusk",
    "colors": {
        "background": "#1d1a26",
        "text": "#d8d2e6",
        "accent": "#c792ea",
        "syn_keyword": "#c792ea",
        "syn_string": "#c3e88d",
    },
}
```

List it in the manifest with the name people will type in `"theme"`:

```jsonc
"themes": [ { "name": "example-dusk", "path": "themes/dusk.json" } ]
```

An icon theme is listed the same way, under `icon_themes`, with the name people will type in
`"icon_theme"`. Its file and its SVG drawings are described in [Icon themes](icon-themes.md);
the drawings' paths are relative to the folder of the icon theme's file. Loading the extension
checks every drawing, and refuses the extension when one does not pass.

```jsonc
"icon_themes": [ { "name": "crab-icons", "path": "icons/crab-icons.json" } ]
```

### 5. Adding a command

A command is a function of the WebAssembly module, with no parameters and no result, exported
under the command's function name. Wye runs it when the action `ext:<id>.<command>` is run.

What a command can do:

- read the **active document**: its text, path, language and selections;
- ask for **replacements** in that text;
- show a **message** in the status bar, and write a **log** line.

How it runs:

- Every run is a **fresh instance** of the module: nothing is kept from one run to the next.
- The command sees the text **as it was when it started**. Offsets are bytes of its UTF-8 text.
- All replacements refer to that original text and must not overlap. They are applied together
  when the command returns, as **one undo step**.
- If the command fails (a trap, or a run that is too long), or asks for replacements that
  overlap, **nothing changes** and the status bar says why.

### 6. The C API: `extensions/wye.h`

Copy `extensions/wye.h` from Wye's source next to your C file. Everything it declares:

**Macros**

| Macro | What it does |
| --- | --- |
| `WYE_COMMAND(name) { ... }` | Defines `void name(void)` and exports it under `name`: the function of a command |
| `WYE_IMPORT(name)` | Marks a declaration as the import `name` of module `wye`; used by the declarations below |

**Functions Wye provides** (all imports of the module `wye`; a module may import nothing else)

| Function | Import | What it does |
| --- | --- | --- |
| `uint32_t wye_text_len(void)` | `text_len` | Bytes in the active document; 0 when there is none |
| `uint32_t wye_text_read(uint32_t offset, char *to, uint32_t len)` | `text_read` | Copies up to `len` bytes from `offset` into `to`; returns how many |
| `uint32_t wye_path(char *to, uint32_t cap)` | `path` | Copies the document's path (what fits in `cap`); returns its whole length |
| `uint32_t wye_language(char *to, uint32_t cap)` | `language` | The same for the language name (`"c"`, `"python"`; empty for plain text) |
| `uint32_t wye_selection_count(void)` | `selection_count` | Number of selections; at least 1 when there is a document |
| `uint32_t wye_selection_start(uint32_t index)` | `selection_start` | Start of a selection; index 0 is the primary one |
| `uint32_t wye_selection_end(uint32_t index)` | `selection_end` | End of a selection; a cursor has start == end |
| `uint32_t wye_replace(uint32_t start, uint32_t end, const char *text, uint32_t len)` | `replace` | Asks to replace bytes `[start, end)` with `len` bytes of UTF-8. Returns 1 when taken, 0 when not (no document, range outside the text or through a character, text not UTF-8) |
| `void wye_message(const char *text, uint32_t len)` | `message` | One line for the status bar, at most 300 bytes |
| `void wye_log(const char *text, uint32_t len)` | `log` | A line on Wye's standard error, at most 4096 bytes, for you as the author |

**Helpers defined in the header** (plain C, compiled into your module)

| Function | What it does |
| --- | --- |
| `void *wye_alloc(uint32_t size)` | Memory that lasts until the command returns, aligned to 8 bytes, grown as needed. NULL when the 16 MiB are used up. No freeing needed |
| `char *wye_text(uint32_t *len)` | The whole text of the document, NUL-terminated, in memory from `wye_alloc`; sets `*len`. NULL when out of memory |
| `uint32_t wye_strlen(const char *s)` | Length of a NUL-terminated string |
| `void wye_say(const char *text)` | `wye_message` for a NUL-terminated string |

Wye never calls into the module except to run a command: there are no callbacks, no events and
no allocator for Wye to call. The module passes its own buffers.

### 7. A minimal example

A command that uppercases the selections, or the whole text when nothing is selected. It is the
`uppercase` command of `extensions/example/example.c`:

```c
#include "wye.h"

// Uppercase: the selections, or the whole text when nothing is selected.
// Only a-z change, so the length in bytes stays the same.
WYE_COMMAND(uppercase) {
    uint32_t len, changed = 0;
    char *text = wye_text(&len);
    if (!text) return;
    uint32_t count = wye_selection_count();
    int whole = 1;
    for (uint32_t i = 0; i < count; i++)
        if (wye_selection_end(i) > wye_selection_start(i)) whole = 0;
    for (uint32_t i = 0; i < (whole ? 1u : count); i++) {
        uint32_t start = whole ? 0 : wye_selection_start(i), end = whole ? len : wye_selection_end(i);
        if (end > len || start >= end) continue;
        for (uint32_t k = start; k < end; k++)
            if (text[k] >= 'a' && text[k] <= 'z') text[k] = (char)(text[k] - 32);
        changed += wye_replace(start, end, text + start, end - start);
    }
    if (!changed) wye_say("Uppercase: nothing to change");
}
```

with this manifest:

```jsonc
{
    "id": "shout",
    "name": "Shout",
    "version": "1.0.0",
    "module": "shout.wasm",
    "commands": [
        { "id": "uppercase", "title": "Uppercase", "keys": "ctrl-alt-u", "menu": "Edit" },
    ],
}
```

The example's `count_words` shows a command that changes nothing and only reports in the status
bar, and `sort_lines` one that uses `wye_alloc` for working memory.

### 8. Compiling to WebAssembly

You need a clang with the `wasm32` target and the `wasm-ld` linker. Apple's clang has neither;
Homebrew's LLVM does:

```sh
brew install llvm lld
```

On Linux, the LLVM packages of the distribution (`clang` and `lld`) provide them.

Then, as `extensions/example/build.sh` does:

```sh
clang --target=wasm32 -O2 -nostdlib -ffreestanding -Wall -Wextra -c shout.c -o shout.o
wasm-ld --no-entry --strip-all shout.o -o shout.wasm
rm shout.o
```

Use the full paths of Homebrew's tools if the system's clang comes first in `PATH`, for example
`/opt/homebrew/opt/llvm/bin/clang` and `/opt/homebrew/opt/lld/bin/wasm-ld`. The example's
`build.sh` looks for them there (and in `/usr/local/opt/...` and `/usr/lib/llvm-*/bin`), and
accepts `CLANG` and `WASM_LD` to override the search.

There is no C library: `-nostdlib -ffreestanding` means no `malloc`, `printf` or `string.h`.
Use `wye_alloc` and write the small helpers you need, as the example does.

### 9. Installing and testing it locally

1. Install the folder: Wye > Extensions > Install Extension from Folder…, or run
   `install-extension:/path/to/my-extension` from a key binding or a script.
2. Open a file and run the command from the command palette (Cmd+Shift+P), its menu or its key.
3. After changing the source, rebuild the module and **install the folder again**: the
   installed copy is replaced and the old one goes to the Trash.

Reload Extensions (`reload-extensions`) reads every installed extension again from
`<config>/extensions/`. Use it after editing an installed copy in place, or after changing a
theme file, which is not reloaded on its own. Reload also reads settings, the keymap and the
menus again, and re-detects the language of open files.

To try an extension without touching your own configuration, run Wye with a throwaway
configuration folder:

```sh
WYE_CONFIG_DIR=/tmp/wye-try wye --no-session ~/some/project
```

### 10. Debugging

- **Loading errors** are shown in the status bar when installing ("not installed: …") and in
  the Extensions panel for an installed extension that does not load. The whole module is
  checked at load: that it is valid, that it imports only the functions above with the right
  types, and that every command's function is exported, takes nothing and returns nothing.
- **Run errors** are shown in the status bar: "Title stopped: REASON", where REASON is one of
  "unreachable code was reached", "memory access out of bounds", "division by zero", "integer
  overflow", "invalid conversion to an integer", "call through an empty table entry", "indirect
  call of the wrong type", "stack exhausted", "it ran for too long". "Title asked for changes
  that overlap" means two replacements overlapped.
- **`wye_log`** writes `wye: [<extension id>] <text>` to Wye's standard error. Start Wye from a
  terminal to see it.
- **`wye_message`** puts one line in the status bar.

The limits of each run:

| Limit | Value |
| --- | --- |
| Memory | 16 MiB (256 pages of 64 KiB) |
| Nested calls | 500 |
| Values on the stack (locals and operands) | 64 Ki |
| Instructions | 100 million per command (large memory fills and copies count by size) |
| Module start function, at load | 10 million instructions |
| Replacements | 100,000 per run, 64 MiB of inserted text |

Past any of them the command stops with a message and the editor goes on. Commands run on the
main thread: a command that uses its whole budget freezes the window for a second or more before
it is stopped.

The interpreter runs WebAssembly 1.0 plus what clang emits by default: sign extension,
saturating conversions, multiple results, `memory.copy`, `memory.fill`, `memory.init` and
`data.drop`. Modules that use threads, SIMD, reference types or more than one table, exceptions,
tail calls, 64-bit memory, or that import memories, tables or globals, are refused at load with
the offset of the problem.

## Search providers

A search provider teaches Wye Agent's `web_search` tool to ask one search service
([agent-browser.md](agent-browser.md#searching)). It is two functions of the extension's
WebAssembly module and a few lines of the manifest:

```jsonc
"search_providers": [
    {
        "id": "brave",                       // what "ai.web.search" names
        "title": "Brave Search",
        "host": "api.search.brave.com",      // the only host the request goes to
        "key_header": "X-Subscription-Token", // the header the key is sent as; optional
        "key_env": "BRAVE_SEARCH_API_KEY",   // the environment variable it is read from
        "request": "brave_request",          // the two functions the module exports
        "results": "brave_results"
    }
]
```

- **`request`** reads the query as its input (`wye_input_len`, `wye_input_read`) and writes the
  path and query string of the request, from `/`, with `wye_search_path` (bytes as they are),
  `wye_search_path_escaped` (the query, or any text that is not the provider's own, as `%XX`)
  and `wye_search_count` (the number of results asked for, 1 to 20): 4000 bytes at most,
  printable ASCII with no space.
- **`results`** reads the answer's body as its input and calls `wye_search_result(title, url,
  extract)` once for each result. Wye keeps the first 20, cuts each field at 2 KB and drops a
  result whose address is not `http://` or `https://`.

A provider never reaches the network. Wye makes the request, over `https`, to the host the
manifest names and no other, follows no redirect, and sends the key
only there. The key comes from the environment, never from a file: start Wye with
`op run --env-file=.env.tpl -- wye .`, where `.env.tpl` holds a reference such as
`BRAVE_SEARCH_API_KEY=op://Company/Brave Search/api-key`.

`extensions/search-brave` in Wye's sources is a whole provider, for Brave Search's API:
`extension.json`, `search.c` and the built `search.wasm` (`build.sh` rebuilds it). Install it
as any extension, then set `"ai": {"web": {"search": "brave"}}`.

## Trust and permissions

- **Search providers** run in the same sandbox as commands: they see the query, or the answer
  of their own service, and nothing of the project. What they return is given to the model as
  content from the web.
- **WebAssembly commands** are sandboxed. They can only call the ten functions above. They see
  only the active document, cannot open files, use the network, run programs, or keep state
  between runs.
- **Grammars and language servers** are native code with no sandbox. Wye asks before installing
  an extension that brings one. A folder copied by hand into `<config>/extensions` is not asked
  about at all.
- An extension's **language server** also starts only in a trusted folder.
- **Themes and languages without a grammar** are data.

## Limits

- Commands see one document, the active file. They cannot move the cursor, open files, ask you
  anything, or run when a file is saved. No command runs in a multibuffer.
- A command cannot keep state between runs.
- A grammar's library is not unloaded. After removing or updating an extension, a new library of
  the same path may only be used at the next start.
- No registry is published for Wye yet: `extension_registry` names one you host. Indexes and
  archives are not signed beyond the SHA-256 the index gives, so the index's server is the one
  trusted; an index over plain http is refused.
- No dependencies between extensions, no automatic updates: Check for Updates is asked for.
- Downloads use `curl`, unpacking `tar`, as for language servers.
- When two extensions bring a language for the same file extension, the one whose id sorts later
  wins; for two themes of the same name, the first. Nothing says so.
- An extension's theme is not reloaded when its file changes: use Reload Extensions.
- Extension menus were checked on macOS only. Without a menu bar, the commands are in the
  palette.
