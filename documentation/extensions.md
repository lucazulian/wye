# Extensions

An extension is a folder that adds things to Wye while it runs, without rebuilding Wye:

- **languages**: file types, indentation, comment markers, and optionally a tree-sitter grammar,
  highlighting and other queries, and a language server;
- **themes** and **icon themes**;
- **commands**: functions of a WebAssembly module, run by Wye's own interpreter in a sandbox.
  They appear in the command palette, in menus and on keys. A command reads and edits the
  project's documents, asks the person for a line of text or a choice, keeps state and reads
  settings;
- **event handlers**: functions of the same module run when a project opens and when a file is
  opened, changed, about to be saved, saved or closed;
- with **permissions** its manifest declares and the person agrees to at installation: programs
  it may run, hosts it may reach, named actions it may run.

Extensions are installed from a folder on your disk or from a registry, which may be signed.
`wye-ext` is a program without a window that makes, checks, runs and packs extensions.
[extension-tutorial.md](extension-tutorial.md) writes one from an empty folder to a registry.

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

### What an extension asks before it is installed

Installing asks first when the extension can do more than edit documents:

> "reach" asks to run tr, touch; reach registry.example.invalid; run the actions select-all,
> open-project:*. Install it?

> "quill" brings native code (a grammar or a language server), not sandboxed. Install it?

Answer **Install** or **Cancel**; cancelled, nothing is installed. The question names every
program, host and action of the manifest's `permissions`, and native code: a **grammar** is a
shared library and a **language server** a program, and both run as Wye does, with no sandbox.
Themes, languages without a grammar and modules that declare no permission do not ask.

What was agreed to is the installed manifest. Installing a copy that declares no more asks
nothing; an update that adds a program, a host or an action asks again, and native code asks
every time. The Extensions panel shows what each extension may do ("May run tr, touch; …").

A language server named by an extension is a server Wye does not know, so in addition it starts
only in a folder you have trusted (Trust This Folder; see
[language-servers.md](language-servers.md)). Programs and requests of an extension also need a
trusted folder: see [Permissions](#permissions).

### Installing from a registry

A registry is a list of extensions, with their versions and where to download each: an
`index.json` on a web server (https only), or a file on disk. Name it in `settings.json`:

```jsonc
{
    // The registry's index: https://, file:// or a path (from the project's folder when
    // relative). Default: "" (none: no public registry is published yet).
    "extension_registry": "https://extensions.example.com/wye/index.json",
    // The Ed25519 public key the index of a registry you host is signed with: 64 hexadecimal
    // digits. With a key, an index without a valid index.json.sig beside it is refused.
    // Default: "" (the index is read unsigned).
    "extension_registry_key": "",
    // What is done about newer versions of installed extensions: "notify", "install" or
    // "off". Default: "notify".
    "extension_updates": "notify",
}
```

![Browse Registry over the index it reads: two extensions, each with the version offered and its description, one marked as asking for permissions](screenshots/extensions.png)

Then:

- **Wye > Extensions > Browse Registry…** lists what the registry offers: the name and the
  version, then whether it is installed (and an update is available), whether it brings native
  code or asks for permissions, and the description. Typing finds an extension by its name or
  by its description; those found by name come first. Choosing one shows what it may do, its
  license and its repository, as the index gives them:

  > Install Shouter 0.3.0? It may run tr; reach api.example.com. License: not said.

  **Install** downloads and installs it; **Cancel** fetches nothing.
- **Wye > Extensions > Check for Updates** compares the installed extensions with the registry
  and says which have a newer version; the panel marks them "update: VERSION".
- **Update Extension** (Wye > Extensions, or the panel's context menu) reads the registry again
  and installs the newer version of the selected extension.

Installing from the registry downloads the archive, checks its SHA-256 against the index, checks
that it holds only files and folders inside its own folder (no links, no absolute paths, no
`..`), unpacks it, checks that its `extension.json` has the id and the version the index lists,
and then installs it as a folder is installed. What the index says an extension may do is what
is shown before the download; what counts is the manifest in the archive, and the question
about native code and permissions is asked of it as for a folder.

**Updates.** `extension_updates` says what is done about newer versions:

| Value | What happens |
| --- | --- |
| `"notify"` | The registry is read by itself at most once a day (when Wye starts, if a day has passed since the last time). The status bar says what is newer ("1 update: tidy 1.1.0") and the panel marks it. Nothing is installed |
| `"install"` | The same, and the updates found are installed, one after the other, by a look made by itself or by Check for Updates. An update that brings native code, or whose index entry or manifest asks for a permission the installed version does not have, is not installed by itself: it stays an update to choose with Update Extension, which asks |
| `"off"` | The registry is read only when you ask: Browse Registry…, Check for Updates, Update Extension |

A window nobody sees (a script, a test, a screenshot) never reads the registry by itself.

**Signature.** `index.json.sig`, beside the index, is the 64 bytes of an Ed25519 signature of the
index's bytes. The index holds the SHA-256 of every archive, so the one signature covers them
all. Which key an index must be signed with is never taken from the registry: it is the one
`extension_registry_key` names. With a key, the index is read only when the signature is that
key's signature of exactly those bytes; without one the index is read unsigned.

| What is wrong | The status bar says |
| --- | --- |
| A byte of the index changed, or another key signed it | registry: the index is not what the registry's key signed |
| There is no `index.json.sig` | registry: its index is not signed: no index.json.sig (…) |
| The key in the settings is not 64 hexadecimal digits | The setting is not taken: the key there was stays |
| An index older than one read before | registry: its index is older than the one read before (serial 3, after 5) |

**Serial.** An index carries a `serial` that grows with every index published. Wye remembers
the highest serial it accepted from each registry, by the index's address, in
`<config>/extensions.json`, and refuses a lower one: an old index, signed in its day, cannot be
served again to bring back a version that was withdrawn.

**Revoked versions.** The index lists the versions its registry took back, each with a reason.
When the index is read, an installed version that is revoked is turned off; the status bar says
so ("turned example 1.0.0 off: the registry revoked it: It was published by mistake.") and the
panel keeps the reason, in red, under the extension. A revoked version is never offered. Turned
on again by hand, it is turned off again the next time the index is read.

**The index, version 2:**

```jsonc
{
    "version": 2,
    "serial": 12,
    "extensions": [
        {
            "id": "quill",                       // as in its extension.json
            "name": "Quill",
            "description": "The Quill language.",
            "repository": "https://example.com/someone/wye-quill",   // https only
            "license": "MIT",
            "versions": [
                {
                    "version": "0.2.0",          // as in its extension.json
                    "api": 2,                    // the API its module uses; 1 when absent
                    "wye": "0.9.0",              // the lowest Wye that runs it; any when absent
                    "permissions": { "exec": ["quillfmt"] },   // as its manifest declares them
                    "native": false,             // it brings a grammar or a language server
                    // https://, file://, a path, or a name beside the index.
                    "archive": "quill-0.2.0.tar.gz",
                    // shasum -a 256 quill-0.2.0.tar.gz
                    "sha256": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"
                },
                {
                    "version": "0.3.0",
                    "native": true,
                    // One archive per platform, for an extension with a grammar.
                    "archives": {
                        "macos-arm64": { "archive": "quill-0.3.0-macos-arm64.tar.gz", "sha256": "…" },
                        "macos-x86_64": { "archive": "quill-0.3.0-macos-x86_64.tar.gz", "sha256": "…" },
                        "linux-x86_64": { "archive": "quill-0.3.0-linux-x86_64.tar.gz", "sha256": "…" },
                        "linux-arm64": { "archive": "quill-0.3.0-linux-arm64.tar.gz", "sha256": "…" }
                    }
                }
            ]
        }
    ],
    "revoked": [
        { "id": "quill", "versions": ["0.1.0"], "reason": "It sent files away." }
    ]
}
```

Of an extension's versions Wye offers the highest one it can install: an `api` it has (1 or 2),
a `wye` no newer than itself, an archive for its platform, not revoked. A version of the wrong
shape (a version that is not a version, a digest that is not 64 lowercase hexadecimal digits,
permissions a manifest could not declare) is left out, and so is an extension with no version
left. An index whose `version` is higher than 2, or whose `serial` is not a whole number, is
refused as a whole.

An entry may also be one version itself, with `version`, `archive`, `sha256` and `native`
beside its `id`: that is all an index of version 1 has, with no `version` and no `serial` at
its top, and such indexes are read as before. `wye-ext pack` prints an entry of this form. For
an id listed twice, the higher version is offered. Versions compare as semantic versions:
`1.10.0` after `1.9.2`, `1.0.0-rc.1` before `1.0.0`.

The archive is a `.tar.gz` of the extension's folder, with `extension.json` at its top or in
its one folder: what `wye-ext pack` writes.

**Hosting a registry.** See [Tools](#tools-wye-ext) for `wye-ext pack`, `key`, `sign` and
`verify`, and the last step of [the tutorial](extension-tutorial.md).

### Turning an extension off

**Turn Extension Off or On** (Wye > Extensions, or the panel's context menu) turns the selected
extension off without removing it: it stays in the panel, marked "off", and its languages,
themes, commands and event handlers go until it is turned on again. Which extensions are off is
kept in `<config>/extensions.json`, with what is remembered of the registries read.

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
registry has a newer one. Under it: why the registry revoked it, if it did; what it may do
("May run …"); and each of its event handlers that failed, once however often it ran.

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

  While a command waits for an answer, the editor is usable; what it then changes is applied
  to the text as it has become.
- **Event handlers** run by themselves: a file saved has no trailing spaces, for instance.
- **Settings**: each setting an extension declares has a row in the Settings tab, under
  Extensions, with its description and its default; or write it in `settings.json`:

  ```jsonc
  {
      // Per extension, the keys its manifest declares. Default: each key's default there.
      "extensions": { "tidy": { "notes_folder": "notes" } },
      // How long a save waits for will-save handlers, in milliseconds, 100 to 10000; past it
      // the file is written as it is. Default: 1500.
      "extension_save_timeout_ms": 1500,
  }
  ```

### Actions and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `extensions` | | Wye > Extensions > Show Extensions | Show or hide the Extensions panel |
| `install-extension` | | Wye > Extensions > Install Extension from Folder… | Choose a folder and install it |
| `install-extension:PATH` | | | Install from PATH, without the dialog |
| `install-extension-dev` | | Wye > Extensions > Install Extension for Development… | Choose a folder and load it where it is |
| `install-extension-dev:PATH` | | | The same from PATH, without the dialog |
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

[extension-tutorial.md](extension-tutorial.md) goes through it step by step. This section is
the reference. Two complete extensions are in Wye's source: `extensions/tidy/` (API version 2:
a will-save handler, a command that asks, a command that searches the project, a setting, and
tests of its own) and `extensions/example/` (API version 1: three commands, a theme, and a
language without a grammar).

### 1. The folder

```
my-extension/
  extension.json          the manifest (required)
  commands.wasm           the WebAssembly module, if there are commands or events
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

`wye-ext new DIR` makes such a folder to start from.

### 2. The manifest, `extension.json`

JSON with comments and trailing commas allowed, at most 1 MiB.

```jsonc
{
    "id": "quill",
    "name": "Quill",
    "version": "0.1.0",
    "api": 2,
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
    "events": [
        { "on": "will-save", "function": "format", "languages": ["quill"] },
        { "on": "open", "function": "greet", "paths": ["docs/**/*.quill", "!docs/old/**"] },
    ],
    "settings": {
        "width": { "type": "number", "default": 80, "description": "Where lines are wrapped." },
    },
    "permissions": {
        "exec": ["quillfmt"],
        "net": ["api.example.com"],
        "actions": ["save", "open-project:*"],
    },
}
```

Top-level keys:

| Key | Required | Meaning |
| --- | --- | --- |
| `id` | yes | 1 to 24 characters of `a-z`, `0-9` and `-`, not starting with `-`. It is the name of the installed folder and part of every command's action name. The folder of an installed extension must have this name |
| `name` | no | Shown in the panel and the palette, one line, at most 60 bytes. Default: the `id` |
| `version` | no | One line, at most 32 bytes. A registry needs a semantic version such as `1.2.3`: it is what updates compare |
| `api` | no | `1` or `2`: which functions the module may import. Default: `1`. Events, settings and permissions need `2` |
| `description` | no | One line, at most 300 bytes |
| `languages` | no | A list of languages, at most 32 |
| `themes` | no | A list of themes, at most 64 |
| `icon_themes` | no | A list of icon themes, at most 16: each a `name` (letters, digits, spaces, `.`, `-` and `_`, at most 48, not `wye`) and the `path` of its file |
| `module` | with commands, events or search providers | The path of the WebAssembly module, at most 16 MiB |
| `commands` | no | A list of commands, at most 200 |
| `search_providers` | no | A list of search services for Wye Agent's `web_search` tool: see [Search providers](#search-providers) |
| `events` | no | A list of event handlers, in the order they run. See [Events](#6-events) |
| `settings` | no | The settings the module reads, by key. See below |
| `permissions` | no | What the module may do outside the documents. See [Permissions](#permissions) |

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

Keys of an event:

| Key | Required | Meaning |
| --- | --- | --- |
| `on` | yes | `project-open`, `open`, `change`, `will-save`, `save` or `close` |
| `function` | yes | The name the module exports for it, at most 64 bytes |
| `languages` | no | The handler runs only for documents of these languages. Not for `project-open` |
| `paths` | no | Globs as in `.gitignore`, on the path inside the project; `!` excludes. The handler runs only for documents one of them takes. A file outside the project matches no glob. Not for `project-open` |

Keys of a setting (the key itself is `a-z`, `0-9` and `_`, starting with a letter, at most 40;
at most 64 settings; at most 64 events and 32 entries in each list of permissions):

| Key | Required | Meaning |
| --- | --- | --- |
| `type` | yes | `"string"`, `"number"` or `"boolean"` |
| `default` | yes | A value of that type; a string of one line, at most 1000 bytes |
| `description` | no | One line, at most 200 bytes: shown in the Settings tab |

A manifest with any mistake is refused as a whole, with the reason. An installed extension that
fails to load appears in the panel in error. `wye-ext check DIR` says the same without Wye.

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

### 5. Commands, and how a function runs

A command is a function of the WebAssembly module, with no parameters and no result, exported
under the command's function name. Wye runs it when the action `ext:<id>.<command>` is run. An
event handler is the same kind of function.

How a function runs:

- **Off the main thread.** The window stays usable while it works. A module in an endless loop
  is stopped when its budget of instructions is used up, with a message, and changes nothing.
- **On a snapshot.** The run sees the project's documents as they were when it started.
  Offsets are bytes of their UTF-8 text.
- **In a fresh instance** of the module: nothing in memory is kept from one run to the next.
  `wye_state_set` keeps what must last.
- **Its effects are applied together when it returns**: edits as one undo step per document,
  then selections, then files created and saved, then documents shown, then the actions it asked
  for. Replacements refer to the original text and must not overlap. If the person typed
  meanwhile, the edits land where their text now is, as a collaborator's edits would.
- **If it fails** (a trap, too long a stretch, replacements that overlap), **nothing changes**
  and the status bar says why. If a file it worked on was closed or created by someone else
  meanwhile, nothing changes either.
- **A function that asks** (`wye_prompt`, `wye_pick`, `wye_confirm`, `wye_exec`, `wye_http`)
  returns when the answer is there: the run waits, without using its budget, and the editor
  goes on.

With `"api": 1` (the default) a module may import the ten functions of version 1 alone, which
work on the active document; its commands are enabled only when there is one. Version 1 modules
load and run as they always did.

### 6. Events

```jsonc
"events": [
    { "on": "will-save", "function": "strip_trailing" },
    { "on": "change", "function": "count", "languages": ["markdown"] },
    { "on": "open", "function": "greet", "paths": ["notes/**"] },
]
```

| Event | When | The handler may not |
| --- | --- | --- |
| `project-open` | Once when a project's workspace starts, before any other event | Edit, save, run actions |
| `open` | A file is opened in the editor | Run actions |
| `change` | 300 ms after the person's last edit of the document (typing, a paste, an undo) | Run actions |
| `will-save` | A save was asked for: the file is written when the handlers are done | Ask the person, save, run actions |
| `save` | The file was written | Save, run actions |
| `close` | The document's last tab was closed | Edit, save, run actions |

`wye_doc_event()` is the document the event is about (0 for `project-open`).

The rules:

- Handlers of one event run **one after the other**, extensions in the order of their ids, the
  handlers of an extension in the manifest's order. Each sees what the one before it changed.
  The handlers of `close` all start at once: there is no document left to pass along.
- **`will-save` holds the save.** The file is written with what the handlers changed, after
  Wye's own trimming of trailing whitespace and before the language server's formatting. The
  save waits `extension_save_timeout_ms` at most (default 1500): past it the file is written as
  it is, the status bar says "saved; NAME was skipped: its will-save handler took too long",
  and what the late handler then asks to change is dropped. What you type while the save waits
  is saved with it: the handlers run again on it first, within the same time.
- **A handler's edits fire no `change`**, for any extension: a handler cannot run itself or
  another in a loop.
- **A handler runs no actions.** An action is whatever the person could do by hand, a save or
  an edit among them, and could bring the same event back.
- **A handler that fails is said once**: in the status bar the first time, and then in the
  Extensions panel under its extension, however often it runs.
- Two windows on one project run a handler **once**: events are the project's, not a window's.
- A document already open when an extension is installed gets no `open`.
- Nothing runs in a folder's extension that is turned off.

### 7. Permissions

```jsonc
"permissions": {
    "exec": ["clang-format", "python3"],      // programs, by name: never a path
    "net": ["api.example.com"],               // hosts, over https
    "actions": ["save", "open-project:*"],    // named actions; "name:*" is any argument
}
```

A module with no `permissions` reads and edits the project's documents, asks the person, keeps
its state and reads its settings: nothing else. Each permission opens one function:

| Permission | Function | What it does, and its limits |
| --- | --- | --- |
| `exec` | `wye_exec` | Runs a listed program with arguments, one a line, started as they are with no shell, in the project's folder. It is confined as an agent's command is (see **Sandbox** in [agent-threads.md](agent-threads.md)): it writes inside the project only, and reaches the network only when the manifest also has `net`. Standard input up to 1 MiB; output up to 64 KiB, standard error with it; 10 seconds; 64 arguments; 16 programs a run |
| `net` | `wye_http` | An HTTPS request (GET, POST, PUT, PATCH, DELETE, HEAD) to a listed host: the URL starts with `https://`, names the host as listed (any port), and holds no user name. A body up to 1 MiB, a response up to 1 MiB, 10 seconds, a URL of 2048 bytes, 16 requests a run |
| `actions` | `wye_action` | Runs a listed action once the command has returned and its own changes are made. `"name:*"` allows `name:` with any argument. A command only: no event handler runs actions. 32 a run |

The rules:

- **Asked at installation**, by name: see
  [What an extension asks before it is installed](#what-an-extension-asks-before-it-is-installed).
  Declined, nothing is installed. An update that declares more asks again.
- **Programs and requests need a trusted folder** (Trust This Folder): in a folder that is not
  trusted they return `WYE_DENIED`.
- **What is not granted returns `WYE_DENIED`** (-2) and is logged, on Wye's standard error, with
  the extension's id: a program or a host the manifest does not list, an action it does not
  list, any of them from a handler that may not.
- **What could not be done returns `WYE_FAILED`** (-3): the program is not installed, it took
  more than 10 seconds, the request had no answer. A program is refused where Wye has no
  sandbox to run it in.
- **Some actions no manifest may list**: installing, removing or changing extensions, trusting
  a folder, anything about permissions, and the commands of other extensions (`ext:…`), which
  would lend one extension what another was granted. A manifest that lists one is refused.

### 8. The C API: `extensions/wye.h`

Copy `extensions/wye.h` from Wye's source next to your C file (`wye-ext new` writes it). Every
function is an import of the module `wye`, named without the `wye_` prefix; every argument and
result is an i32. A module may import nothing else. Functions that give text copy what fits in
`cap` and return the whole length.

**Macros**

| Macro | What it does |
| --- | --- |
| `WYE_COMMAND(name) { ... }` | Defines `void name(void)` and exports it under `name`: the function of a command |
| `WYE_EVENT(name) { ... }` | The same for the function of an event |
| `WYE_IMPORT(name)` | Marks a declaration as the import `name` of module `wye` |
| `WYE_CANCELLED` (-1), `WYE_DENIED` (-2), `WYE_FAILED` (-3) | What the functions that ask return when the person closed the question, when it is not granted, when it could not be done |

**Version 1: the active document**

| Function | What it does |
| --- | --- |
| `uint32_t wye_text_len(void)` | Bytes in the active document; 0 when there is none |
| `uint32_t wye_text_read(uint32_t offset, char *to, uint32_t len)` | Copies up to `len` bytes from `offset` into `to`; returns how many |
| `uint32_t wye_path(char *to, uint32_t cap)` | The document's whole path |
| `uint32_t wye_language(char *to, uint32_t cap)` | The language name (`"c"`, `"python"`; empty for plain text) |
| `uint32_t wye_selection_count(void)` | Number of selections; at least 1 when there is a document |
| `uint32_t wye_selection_start(uint32_t index)`, `wye_selection_end(index)` | A selection's bounds; index 0 is the primary one; a cursor has start == end |
| `uint32_t wye_replace(uint32_t start, uint32_t end, const char *text, uint32_t len)` | Asks to replace bytes `[start, end)` with `len` bytes of UTF-8. Returns 1 when taken, 0 when not (no document, range outside the text or through a character, text not UTF-8) |
| `void wye_message(const char *text, uint32_t len)` | One line for the status bar, at most 300 bytes |
| `void wye_log(const char *text, uint32_t len)` | A line on Wye's standard error, at most 4096 bytes, for you as the author |

**Version 2** (`"api": 2`). A `wye_doc` is a document of the project for the length of the run;
0 is no document, and every function given 0, or a number that is no document, answers 0.

| Area | Functions | What they do |
| --- | --- | --- |
| Documents | `wye_doc_active()`, `wye_doc_event()`, `wye_doc_count()`, `wye_doc_at(index)` | The active document: the file in front, or, in a tab that shows parts of several files, the file of the part the cursor is in. The document an event is about. The open documents |
| | `wye_doc_open(path, len)` | A file of the project, read without being shown. The path is relative to the project's folder and cannot leave it. 0 when there is no such file, or it is not text |
| | `wye_doc_create(path, len)` | A new, empty file. 0 when it exists. It is written when the run asks to save it |
| Reading | `wye_doc_len(doc)`, `wye_doc_read(doc, offset, to, len)` | The text as it was when the run got the document |
| | `wye_doc_path(doc, to, cap)`, `wye_doc_language(doc, to, cap)`, `wye_doc_dirty(doc)` | Its path inside the project (the whole path for a file outside it, nothing for an untitled document), its language, 1 when it has unsaved changes |
| Editing | `wye_doc_replace(doc, start, end, text, len)` | As `wye_replace`, in any document |
| Selections | `wye_doc_selection_count(doc)`, `wye_doc_selection_start(doc, index)`, `wye_doc_selection_end(doc, index)` | The selections as they were, the primary one first |
| | `wye_doc_select(doc, ranges, count)` | Sets the selections, the primary one first, in a tab that shows the document. The offsets are of the original text and follow the run's own replacements: the start of a replaced range stays before the new text and its end goes after it, so a range that was replaced selects its replacement; a cursor counts as an end |
| Showing and saving | `wye_doc_show(doc)` | Opens the document in a tab, in front, with its primary selection in view |
| | `wye_doc_save(doc)` | Saves it once the edits are made, as Save does. 0 for a document with no file |
| Files | `wye_files(glob, glob_len, to, cap)` | The project's files whose path the glob takes (`**/*.c`), one a line, as the file tree has them: what the project ignores is not listed |
| Asking | `wye_prompt(title, title_len, initial, initial_len, to, cap)` | A line of text typed by the person. Its length, or `WYE_CANCELLED` |
| | `wye_pick(title, title_len, items, items_len)` | One of `items`, lines separated by `\n`. Its index, or `WYE_CANCELLED` |
| | `wye_confirm(text, len)` | Yes (1), No (0), or `WYE_CANCELLED` |
| Output | `wye_output(text, len)` | Appends to the Output tab named after the extension |
| State | `wye_state_get(key, key_len, to, cap)`, `wye_state_set(key, key_len, value, value_len)` | What the extension keeps for this project from one run to the next. An empty value removes the key. Written when the run returns, under `<config>/extension-state/<id>/`, and removed with the extension |
| Settings | `wye_setting(key, key_len, to, cap)` | A setting the manifest declares, as text: the person's value from `"extensions"` of `settings.json`, or the manifest's default. Numbers and booleans as JSON writes them |
| Permissions | `wye_action(name, len)`, `wye_exec(args, args_len, input, input_len, to, cap, &len)`, `wye_http(method, method_len, url, url_len, body, body_len, to, cap, &len)` | See [Permissions](#7-permissions). `wye_exec` returns the exit status and `wye_http` the response's status |

What each refuses, answering 0 (or `WYE_CANCELLED` for the functions that ask): a handle that
is no document; a path that is absolute, has `..` or leaves the project; text that is not
UTF-8; a range outside the text, or through the middle of a character; more than the limits
below.

**Helpers defined in the header** (plain C, compiled into your module)

| Function | What it does |
| --- | --- |
| `void *wye_alloc(uint32_t size)` | Memory that lasts until the function returns, aligned to 8 bytes, grown as needed. NULL when the 16 MiB are used up. No freeing needed |
| `char *wye_text(uint32_t *len)`, `char *wye_doc_text(wye_doc doc, uint32_t *len)` | The whole text of the active document, or of `doc`, NUL-terminated, in memory from `wye_alloc`; sets `*len`. NULL when out of memory or there is no document |
| `uint32_t wye_strlen(const char *s)` | Length of a NUL-terminated string |
| `void wye_say(const char *text)`, `void wye_print(const char *text)` | `wye_message` and `wye_output` for a NUL-terminated string |
| `int32_t wye_prompt_text(const char *title, const char *initial, char *to, uint32_t cap)` | `wye_prompt` with NUL-terminated strings; the answer is NUL-terminated |
| `uint32_t wye_setting_text(const char *key, char *to, uint32_t cap)` | `wye_setting` with a NUL-terminated key and answer |
| `uint32_t wye_join(char *to, uint32_t cap, const char *a, const char *b, const char *c, const char *d)` | The four strings one after the other; returns the length |
| `uint32_t wye_line_item(char *to, uint32_t cap, const char *path, uint32_t path_len, …)` | One line of a list for `wye_pick`: a path, a line number and the line's text |

Wye never calls into the module except to run a command or a handler: there are no callbacks
and no allocator for Wye to call. The module passes its own buffers.

### 9. Limits of a run

| Limit | Value |
| --- | --- |
| Memory | 16 MiB (256 pages of 64 KiB) |
| Nested calls | 500 |
| Values on the stack (locals and operands) | 64 Ki |
| Instructions | 10 million per stretch: from the start, or from an answer, to the next question or the end (large memory fills and copies count by size) |
| Waits for an answer | 1000 per run, of which 32 questions to the person |
| Module start function, at load | 10 million instructions |
| Replacements | 100,000 per run, 64 MiB of inserted text |
| Documents opened or created | 64 per run |
| Selections set at once | 1000 |
| Items of a picker | 2000; a title of 160 bytes |
| Files one `wye_files` lists | 20,000; a path or a glob of 1024 bytes |
| An answer, a list of files or of items | 1 MiB |
| Output | 1 MiB per run |
| State | A key of 64 bytes, a value of 64 KiB, 1 MiB in all per extension and project |
| Programs, requests, actions | 16, 16 and 32 per run; see [Permissions](#7-permissions) |

Past any of them the function that asked answers 0 or the run stops with a message; the editor
goes on.

The interpreter runs WebAssembly 1.0 plus what clang emits by default: sign extension,
saturating conversions, multiple results, `memory.copy`, `memory.fill`, `memory.init` and
`data.drop`. Modules that use threads, SIMD, reference types or more than one table, exceptions,
tail calls, 64-bit memory, or that import memories, tables or globals, are refused at load with
the offset of the problem.

### 10. Compiling to WebAssembly

You need a clang with the `wasm32` target and the `wasm-ld` linker. Apple's clang has neither;
Homebrew's LLVM does:

```sh
brew install llvm lld
```

On Linux, the LLVM packages of the distribution (`clang` and `lld`) provide them.

Then, as `extensions/tidy/build.sh` and the `build.sh` of `wye-ext new` do:

```sh
clang --target=wasm32 -O2 -nostdlib -ffreestanding -Wall -Wextra -c shout.c -o shout.o
wasm-ld --no-entry --strip-all shout.o -o shout.wasm
rm shout.o
```

Use the full paths of Homebrew's tools if the system's clang comes first in `PATH`, for example
`/opt/homebrew/opt/llvm/bin/clang` and `/opt/homebrew/opt/lld/bin/wasm-ld`. The `build.sh`
scripts look for them there (and in `/usr/local/opt/...` and `/usr/lib/llvm-*/bin`), and accept
`CLANG` and `WASM_LD` to override the search.

There is no C library: `-nostdlib -ffreestanding` means no `malloc`, `printf` or `string.h`.
Use `wye_alloc` and the helpers of `wye.h`.

Any language that compiles to plain WebAssembly imports can use the same functions. The
toolchain checked is Homebrew's clang 22 with wasm-ld 22 and the flags above; no other
language's toolchain was tried.

### 11. Installing for development

**Wye > Extensions > Install Extension for Development…** (or the action
`install-extension-dev:PATH`) loads a folder where it is, without copying it. The panel marks it
"(development)". When a file of the folder changes, for instance `build.sh` wrote the module
again, the extension is loaded again within half a second: "loaded heading again", or
"heading was not loaded again: REASON" when the new one does not load, and the one before
stays out until it does.

It asks about native code and permissions as any installation does. A manifest that comes to
declare more than was agreed to is not loaded: install the folder for development again to be
asked. Remove Extension lets the folder go and leaves it as it is. A development install lasts
until Wye quits.

Reload Extensions (`reload-extensions`) reads every installed extension again from
`<config>/extensions/`. Use it after editing an installed copy in place, or after changing a
theme file, which is not reloaded on its own. Reload also reads settings, the keymap and the
menus again, and re-detects the language of open files.

To try an extension without touching your own configuration, run Wye with a throwaway
configuration folder:

```sh
WYE_CONFIG_DIR=/tmp/wye-try wye --no-session ~/some/project
```

### 12. Debugging

- **Loading errors** are shown in the status bar when installing ("not installed: …") and in
  the Extensions panel for an installed extension that does not load. The whole module is
  checked at load: that it is valid, that it imports only functions of its API version with the
  right types, and that every command's and event's function is exported, takes nothing and
  returns nothing. `wye-ext check` says the same.
- **Run errors** are shown in the status bar: "Title stopped: REASON", where REASON is one of
  "unreachable code was reached", "memory access out of bounds", "division by zero", "integer
  overflow", "invalid conversion to an integer", "call through an empty table entry", "indirect
  call of the wrong type", "stack exhausted", "it ran for too long". "Title asked for changes
  that overlap" means two replacements overlapped.
- **`wye_log`** writes `wye: [<extension id>] <text>` to Wye's standard error. Start Wye from a
  terminal to see it. What was denied is logged there too.
- **`wye_output`** appends to the extension's Output tab, and **`wye_message`** puts one line
  in the status bar.
- **`wye-ext run`** runs a function without the editor and prints all it would do.

## Tools: `wye-ext`

`wye-ext` is built with Wye (`build/debug/wye-ext`, `build/release/wye-ext`). It has no window
and builds on Linux and macOS: an author uses it to test, and a registry to check and pack.

| Command | What it does |
| --- | --- |
| `wye-ext new DIR` | A folder to start from: `extension.json`, `wye.h`, a command in C, `build.sh` |
| `wye-ext check DIR` | What installing would check, with the reason when it fails; then what the extension brings and may do |
| `wye-ext run DIR NAME [options]` | Runs a command (by its id) or any exported function, and prints what it said and what it would change. Nothing is written |
| `wye-ext pack DIR [--out DIR]` | Writes `<id>-<version>.tar.gz` and prints its entry for a registry's index: digest, api, permissions |
| `wye-ext key` | Prints the public key of the secret seed in `$WYE_EXT_KEY` |
| `wye-ext sign INDEX` | Writes `INDEX.sig`, the seed's signature of an index, and prints the public key. Only a file that is an index is signed |
| `wye-ext verify INDEX KEY` | Whether `INDEX.sig` is that key's signature of `INDEX` |

It exits with 0, with 1 when the extension or the run failed, and with 2 for arguments it does
not understand.

Options of `run`:

| Option | Meaning |
| --- | --- |
| `--file F` | A document; the first is the active one, and the event's. May be given several times |
| `--project DIR` | Where paths, `wye_doc_open` and `wye_files` look. Default: the current folder |
| `--answers A` | A file with one answer a line for what the function asks: the text of a prompt, the index of a pick (the first item is 0), `yes` or `no`; `cancel` closes the question, and so does a line too few |
| `--event KIND` | Runs the function as the handler of that event, with what the event refuses |
| `--setting KEY=VALUE` | A setting's value. May be given several times |

What it prints, in order: `message:`, `log:` and `output:` lines; `prompt|pick|confirm: title ->
answer` for each question; `file NAME (new) (saved) (shown):` and its text for each document
changed; `selection NAME: start-end`; `state: key = value`; `action: name`.

```sh
$ wye-ext run . insert-heading --project try --file try/notes.md --answers try/answers.txt
prompt: Heading -> Plans
file notes.md:
# Plans
Notes
first line
selection notes.md: 8-8
```

Compared with a file of what is expected, that is a test: `extensions/tidy/test.sh` does so.
Programs and requests are denied in `wye-ext run`: a test does not leave the machine.

**Signing.** The secret is a seed of 32 random bytes, written as 64 hexadecimal digits.
`wye-ext` reads it from the environment variable `WYE_EXT_KEY`, never from an argument or a
file. Keep it where secrets are kept and give it to the one command that needs it, for
instance with the 1Password CLI:

```sh
# .env.tpl holds: WYE_EXT_KEY=op://Company/Wye Registry/signing-seed
op run --env-file=.env.tpl -- wye-ext sign index.json
```

The public key `wye-ext key` prints is what users put in `extension_registry_key`. The
signature is a plain Ed25519 signature of the file's bytes, so other tools check it too
(`openssl pkeyutl -verify -rawin`).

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
- **WebAssembly modules** are sandboxed. They call only the functions of `wye.h`. They read and
  edit the project's documents, and reach outside them only through the permissions their
  manifest declares and the person agreed to: listed programs, confined to the project; listed
  hosts, over https; listed actions.
- **Programs and requests** run only in a trusted folder.
- **Grammars and language servers** are native code with no sandbox. Wye asks before installing
  an extension that brings one, every time. A folder copied by hand into `<config>/extensions`
  is not asked about at all.
- An extension's **language server** also starts only in a trusted folder.
- **Themes and languages without a grammar** are data.
- **A registry's index** is trusted as far as its signature goes: with
  `extension_registry_key`, only what the key signed is read, and never an older index than
  one read before. Without a key, the index's server is the one trusted.

## Limits

What is not done:

- **No public registry is published for Wye yet.** `extension_registry` starts empty and names
  a registry you host; the place of a public registry's address and key is in the code
  (`EXT_PUBLIC_REGISTRY` in `src/ext/registry.h`), empty. The repository of such a registry,
  its checks and its publishing by pull request do not exist.
- One registry at a time. No dependencies between extensions.
- The daily look for updates was not shown by a machine: a window nobody sees never looks by
  itself, so the tests ask with Check for Updates. When the day has passed is tested apart.
- Extensions do not draw: no panels, views, decorations or status bar items of their own.
- Extensions are not providers: no diagnostics, completions, formatters registered as such,
  debug adapters or model tools.
- A grammar is native code that asks first: grammars do not run in the sandbox. A grammar's
  library is not unloaded; after removing or updating an extension, a new library of the same
  path may only be used at the next start.
- `wye_exec` does not run on a remote project, and is refused where Wye has no sandbox for it.
- There is no embedded scripting language: the interface is WebAssembly, and what makes writing
  easy is `wye-ext new`, the development install and `wye-ext run`.
- A document already open when an extension is installed gets no `open`; `project-open` runs
  once for each start of a workspace.
- A save made by autosave runs no `will-save` handlers.
- An event handler runs no actions.
- `wye-ext run` denies programs and requests.
- A development install lasts until Wye quits.
- `wye_http` making a request was not shown by a machine: its checks (host, scheme, trust,
  permission) are tested, the request itself is not.
- Which archive a platform gets is tested on the index; no extension with a grammar was
  installed from a registry by a test.
- Ed25519 verification is hand-written and tested against RFC 8032's vectors and against
  OpenSSL's verification of the same signature; it was not reviewed by a cryptographer.
- A property test covers signatures; for the drawing of the Extensions panel no headless test
  exists, so mutants there are not reached by `make mutate`.
- Mutation runs leave survivors. `src/base/sha512.c` scores 96.0% and `ed25519.c` 93.8%: what
  is left there is the high half of a length no test can reach, sizes of arrays, and the
  carries and rounding inside `fe_bytes` and `scalar_reduce`, which no vector made by hand
  separates. Of `src/ext`, the changed lines of `registry.c` score 78.4% and of `wasm.c` 78.2%,
  and samples of 150 to 200 mutants of `extension.c`, `run.c` and `tool.c` 82.0%, 75.0% and
  73.8%. Most survivors there are the lengths at which a name, a reason or a list is cut,
  which the tests do not meet exactly, memory released, and `ext_registry_pack`, which only
  the tool's tests run.
- Downloads use `curl`, unpacking `tar`, as for language servers.
- When two extensions bring a language for the same file extension, the one whose id sorts later
  wins; for two themes of the same name, the first. Nothing says so.
- An extension's theme is not reloaded when its file changes: use Reload Extensions.
- Extension menus were checked on macOS only. Without a menu bar, the commands are in the
  palette.
