# Language servers

Wye talks to language servers to give completion, problems, hover, navigation, rename, code
actions, formatting, inlay hints, semantic colors, the uses of a name, code lenses, links, call
and type hierarchies, and imports updated when files move. Most servers need no setup. The first time
a file needs a server, Wye finds it on your system or downloads it.

![clangd on Wye's sources: the completions of a name half typed, with where each comes from, and the problem in the status bar](screenshots/language-servers.png)

In this document "Cmd" means Command on macOS and Control on Linux, unless a key is marked as
different on Linux.

## Using it

Open a source file. The status bar shows a bolt icon for the language servers and, next to it,
the number of errors and warnings the servers have reported, in all files. The bolt is dim when
no server runs, yellow while one is starting and red when one has failed. While a server is
busy (indexing, for example) the status bar says what it is doing.

### What the servers give

| Feature | How you get it |
| --- | --- |
| Completion | Appears as you type a word, or after a character the server names (such as `.`). Ctrl+Space asks for it. Enter or Tab accepts; Tab then moves between the placeholders of a snippet. Your own [snippets](snippets.md) are in the same list, also where no server runs. |
| Hover | Rest the mouse on a word for 0.4 s, or press Cmd+I. Shows the problems at that place and the documentation. You can move the pointer onto the box and scroll it. Code in the documentation is colored by the language its block names, else by the file's; a click on a link follows it, and Go > Open Link opens the documentation's link, or lists them when there are several. The same holds for the documentation beside the completion list. |
| Signature help | Appears when you type a character the server names (usually `(`), or with Cmd+Shift+Space. The current parameter is marked. |
| Problems | Errors and warnings are underlined. The message of the problem at the cursor shows in the status bar. F8 and Shift+F8 go to the next and previous problem in the file. Cmd+Shift+M opens the Problems view: every error and warning the servers have reported, in all files, in one tab you can edit (see below). |
| Go to definition | F12, or Cmd+click on a name. With several results, a list opens. |
| Type definition, implementation | From the Go menu or the palette; Cmd+F12 for implementation. |
| References | Shift+F12. They open together in a "References" tab, as excerpts of each file. |
| Back and forward | Ctrl+- and Ctrl+Shift+- (Ctrl+Alt+- and Ctrl+Shift+- on Linux) move through the places you jumped from. |
| Rename | F2, then type the new name. A server that prepares renames is asked at the same time whether the name at the cursor can be renamed: if not, the question closes and the status bar says so; if the server suggests the name to start from, it replaces the word in the question, unless you already typed. |
| Code actions | Cmd+. shows the fixes and refactorings the server offers at the cursor. |
| Format | Alt+Shift+F formats the whole document. Edit > Format Selection formats the selected lines only. A server that formats as you type (after `;` or `}`, as it says) does so when you type that character, unless `format_on_type` is false. |
| Uses of a name | Rest the cursor on a name: its other uses in the file are tinted, writes and reads alike. `document_highlights` turns it off. |
| Code lenses | Notes a server writes about a line, such as "3 references" or "Run test", shown dimmed in a row of their own above the line, from where its text starts; the lines keep their numbers. A click on that row runs the line's lens, or lists them when it has several; Edit > Code Lens… lists those of the cursor's line. Choosing one runs its command on the server. Commands meant for another editor are not run, and the status bar says so. `code_lens` turns them off. |
| Links | A server's links (an `#include`, a URL in a comment) have a thin line under them. Cmd+click (Ctrl+click on Linux) on one opens it, as Go > Open Link does for the one at the cursor: a file in Wye, a web address in the browser. |
| Colors | In a file that is not a stylesheet, the colors a server finds in the text (`textDocument/documentColor`) have a square of their color before them, as the colors of a stylesheet have (see [Display](display.md)). `color_swatches` turns them off. |
| Linked edits | Where a server says that two places hold one text (`textDocument/linkedEditingRange`: the two names of a tag, in a language whose tags Wye does not read itself), typing in one changes the other. `linked_edits` turns it off. |
| Inline completions | A server that offers them (`textDocument/inlineCompletion`) is asked when typing pauses: what it would write is grey text at the cursor, written with Tab and dropped by Escape or by typing something else. See [AI agent](ai-agent.md#inline-completions). `inline_completions` turns them off. |
| Callers and calls | Go > Show Callers lists the functions that call the one at the cursor; Go > Show Calls those it calls. They open as excerpts in a tab, as references do. |
| Supertypes and subtypes | Go > Show Supertypes and Show Subtypes, the same way, for the type at the cursor. |
| Folds and wider selections | Where the language has no grammar in Wye, Toggle Fold folds the server's ranges, and Expand Selection and Shrink Selection follow the server's. |
| Moving files | Renaming or moving a file or folder in the file tree first asks the servers that update imports (TypeScript, rust-analyzer...) for the edits it needs, waiting at most 1.5 s; they are made unsaved, as a rename's are. Servers that watch files hear about the files that change on disk, from git or another program. |
| Symbols | "Language server symbols" in the palette lists the symbols of the file. Cmd+T (Go to Symbol in Project) asks the server for symbols across the project. |
| Inlay hints | Types and parameter names shown in the text. Off by default; turn on with View > Toggle Inlay Hints or the `inlay_hints` setting. |
| Semantic colors | The server colors names (types, functions, macros, members) on top of the grammar's colors, except where the grammar found a keyword: racket-langserver, for one, calls a macro of the file a variable. On by default. |

An action that the server of the file does not offer is greyed out in the menus. If you use it
anyway, the status bar says "the language server does not offer this".

Rename and code actions can change several files. Wye checks every change before it makes the
first one: if one file cannot be changed, none is. Files that were not open are shown together
in a "Changes" tab, unsaved, so you can review them before saving. Undo in any of these files
undoes the change in all of them. If one of them was edited since, only the file in front is
undone and the status bar says so. A rename is refused when the text changed while the server
was working on it.

A change can also create, rename and delete files, as a refactoring that moves code to a new
module does. The steps are played in the order the server gave, against what is on disk,
before the first is made: a file created where one exists, a rename of a missing file or onto
an existing one, the deletion of a missing file or of a folder without `recursive`, or text
edits for a file that is not there at that point, refuse the whole change, unless the server
said to replace (`overwrite`) or to leave the step out (`ignoreIfExists`,
`ignoreIfNotExists`). A change that names a path outside the project is refused too. A new
file is written empty, with the folders it needs, and its text comes as an unsaved edit like
the others; a renamed file keeps its unsaved edits and its tab, and the servers are told
(`workspace/didRenameFiles`). A deleted or replaced file goes to the Trash, and to the local
history, as from the file tree. If the disk refuses a step, the steps before it stay made and
the status bar names the one that failed.

**The Problems view.** View > Problems (Cmd+Shift+M) opens one tab with the lines around
every error and warning the servers have reported, file by file, each message written after
its line (`error: ...`, `warning: ...`). It is the project's diagnostics in one place, and it is
text like any other: fix a problem where it is shown, and the edit goes to the file (Cmd+S in
the view saves the files changed through it). The view follows the servers while it is open:
when they report a problem fixed or a new one, its excerpts are made again, the cursor kept on
the line it was on, without asking again. Cmd+Shift+M with the view open brings it to the
front, made again. Alt+Enter opens the file at the cursor's line. `"diagnostics":
{"include_warnings": false}` lists errors only. A server reports what it checked: most check
the files that are open, some (rust-analyzer, gopls) the whole project.

In excerpts (references, problems, search results), go to definition, type definition,
implementation, references and rename work on the file the excerpt comes from. For other
features, open the file first with Alt+Enter.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `complete` | Ctrl+Space | | Asks for completion |
| `hover` | Cmd+I | | Shows the hover box |
| `signature-help` | Cmd+Shift+Space | | Shows the signature of the call |
| `go-to-definition` | F12, Cmd+click | Go; editor context menu | Goes to the definition |
| `go-to-type-definition` | | Go; editor context menu | Goes to the definition of the type |
| `go-to-implementation` | Cmd+F12 | Go; editor context menu | Goes to the implementation |
| `find-references` | Shift+F12 | Go > Find All References; editor context menu | Shows every reference |
| `go-to-project-symbol` | Cmd+T | Go > Go to Symbol in Project… | Searches the server's symbols of the project |
| `language-server-symbols` | | | Lists the server's symbols of the file |
| `rename` | F2 | Edit > Rename Symbol…; editor context menu | Renames the name at the cursor |
| `code-actions` | Cmd+. | Edit > Code Actions…; editor context menu | Fixes and refactorings |
| `format-document` | Alt+Shift+F | Edit > Format Document; editor context menu | Formats the file |
| `format-selection` | | Edit > Format Selection; editor context menu | Formats the selection |
| `code-lens` | | Edit > Code Lens…; editor context menu | Runs one of the code lenses of the line |
| `show-incoming-calls` | | Go > Show Callers; editor context menu | The functions that call the one at the cursor |
| `show-outgoing-calls` | | Go > Show Calls | The functions it calls |
| `show-supertypes` | | Go > Show Supertypes; editor context menu | The supertypes of the type at the cursor |
| `show-subtypes` | | Go > Show Subtypes | Its subtypes |
| `open-link` | | Go > Open Link | Opens the link of the documentation shown (a list when there are several), else the link the server reports at the cursor |
| `next-problem` | F8 | Go > Next Problem | Next problem in the file, wrapping around |
| `previous-problem` | Shift+F8 | Go > Previous Problem | Previous problem in the file |
| `problems` | Cmd+Shift+M | View > Problems | Errors and warnings of the project, as excerpts |
| `go-back` | Ctrl+- (Linux: Ctrl+Alt+-) | Go > Back | Back to where you jumped from |
| `go-forward` | Ctrl+Shift+- | Go > Forward | Forward again |
| `toggle-inlay-hints` | | View > Toggle Inlay Hints | Inlay hints on or off for this run |
| `language-servers` | | View > Language Servers | The list of servers (see below) |
| `restart-language-servers` | | Help > Restart Language Servers | Stops every server and starts it again |
| `trust-folder` | | Help > Trust This Folder… | Asks again whether to trust the project: for a server that waits, else for git, else for the project's own Python |
| `server-log:NAME` | | | Opens the log of the server NAME, for example `server-log:clangd` |

In completion, Up and Down (or Ctrl+P and Ctrl+N) choose an item, Enter and Tab accept it.

### The Language Servers list

Click the bolt in the status bar, or choose View > Language Servers. A menu lists each server
that has been started and what it is doing: "starting", "waiting for trust", a download in
progress, its indexing progress, or why it stopped. Choosing a server opens its log. The menu
also has Restart Language Servers, Trust This Folder and Toggle Inlay Hints.

A server's error output goes to `logs/<server>.log` in the configuration folder (see
[settings.md](settings.md)). The file is overwritten each time the server starts.

### Turning servers off

- `wye --no-lsp` starts no language server in that run (see [command-line.md](command-line.md)).
- `"enabled": false` in the `lsp` settings turns off the server of one language.

## Default servers

Each language has at most one server by default; `additional_servers` in the settings adds
others. The keys are the language names used in the settings.

| Language (settings name) | Server | How Wye gets it | Waits for trust |
| --- | --- | --- | --- |
| C, C++, Objective-C, Arduino (`c`, `cpp`, `objc`, `arduino`) | clangd | Download from GitHub; not on Linux on ARM, use the package manager there | No |
| Rust (`rust`) | rust-analyzer | Download from GitHub | Yes |
| Python (`python`) | pyright | npm | No |
| Java (`java`) | Eclipse JDT Language Server, as `jdtls` | Not downloaded: `brew install jdtls`, or your system's package | Yes |
| Kotlin (`kotlin`) | JetBrains' kotlin-lsp, run as `kotlin-lsp --stdio` | Not downloaded: `brew install JetBrains/utils/kotlin-lsp`, or from its releases | Yes |
| C# (`csharp`) | csharp-ls | Not downloaded: `dotnet tool install --global csharp-ls` | Yes |
| F# (`fsharp`, `fsharp_signature`) | FsAutoComplete | Not downloaded: `dotnet tool install --global fsautocomplete` | Yes |
| Swift (`swift`) | sourcekit-lsp | Comes with Swift (Xcode on macOS) | Yes |
| Nim (`nim`) | nimlangserver | Not downloaded: `nimble install nimlangserver` | Yes |
| OpenSCAD (`openscad`) | openscad-lsp, run as `openscad-lsp --stdio` | Not downloaded: `cargo install openscad-lsp` | No |
| Scala (`scala`) | Metals | Not downloaded: `cs install metals` (Coursier) | Yes |
| Elm (`elm`) | elm-language-server; needs `elm` on the `PATH` | npm | No |
| Ada (`ada`) | Ada Language Server, as `ada_language_server` | Not downloaded: with Alire, or from AdaCore's releases | No |
| Perl (`perl`) | PerlNavigator, run as `perlnavigator --stdio`; needs `perl` on the `PATH`. It checks a file by compiling it (`perl -c`), which runs its `BEGIN` blocks | npm | Yes |
| PHP (`php`) | Intelephense: free to use, not open source; its premium features ask for a licence key | npm | No |
| TypeScript, TSX, JavaScript (`typescript`, `tsx`, `javascript`) | The server built into TypeScript 7 (`tsc --lsp`) | npm | No |
| GraphQL (`graphql`) | graphql-language-service-cli, run as `graphql-lsp server -m stream`; it needs a GraphQL configuration (`graphql.config.yml`, `.graphqlrc`...) naming the schema | npm | Yes: the configuration can be a JavaScript or TypeScript file |
| Terraform (`terraform`) | terraform-ls, run as `terraform-ls serve`; `terraform` on the `PATH` for providers' schemas | Not downloaded: `brew install hashicorp/tap/terraform-ls`, or from HashiCorp's releases | Yes: it runs `terraform` |
| Bash (`bash`) | bash-language-server | npm | No |
| AWK (`awk`) | awk-language-server | npm | No |
| Elixir (`elixir`) | Expert, the official server | Download from GitHub; needs Elixir installed | Yes |
| Erlang (`erlang`) | ELP, the build for the installed Erlang | Download from GitHub; needs Erlang installed | Yes |
| Lua (`lua`) | lua-language-server | Download from GitHub | No |
| Haskell (`haskell`) | haskell-language-server | Not downloaded: `ghcup install hls` | Yes |
| OCaml (`ocaml`, `ocaml_interface`) | ocamllsp | Not downloaded: `opam install ocaml-lsp-server` | Yes |
| Lean (`lean`) | `lake serve` | Not downloaded: install Lean with elan | Yes |
| Clojure (`clojure`) | clojure-lsp | Download from GitHub | Yes |
| Racket (`racket`) | racket-langserver, run as `racket -l racket-langserver` | Not downloaded: install Racket, then `raco pkg install racket-langserver` | Yes |
| Nix (`nix`) | nil | Not downloaded: `nix profile install nixpkgs#nil` | Yes |
| Gleam (`gleam`) | `gleam lsp` | Comes with Gleam | Yes |
| Assembly (`asm`) | asm-lsp | Not downloaded: `cargo install asm-lsp` | Yes |
| R (`r`) | languageserver | Not downloaded: in R, `install.packages("languageserver")` | Yes |
| Roc (`roc`) | roc_language_server | Comes with Roc | Yes |
| Ruby (`ruby`) | ruby-lsp | Not downloaded: `gem install ruby-lsp` | Yes |
| Zig (`zig`) | zls | Not downloaded: install the zls that matches your Zig | Yes |
| LaTeX (`latex`) | texlab | Download from GitHub | Yes |
| Go, go.mod (`go`, `gomod`) | gopls | Not downloaded: `go install golang.org/x/tools/gopls@latest` | Yes |
| Dockerfile (`dockerfile`) | dockerfile-language-server | npm | No |
| CMake (`cmake`) | neocmakelsp | Download from GitHub | No |
| CSS, SCSS, Less (`css`, `scss`, `less`) | `vscode-css-language-server` | npm | No |
| HTML (`html`) | `vscode-html-language-server` | npm | No |
| JSON (`json`, `jsonc`) | `vscode-json-language-server` | npm | No |
| JSON Lines (`jsonl`) | None: JSON's server would report every line after the first | | |
| Julia (`julia`), Protocol Buffers (`proto`), Prolog (`prolog`), INI (`ini`), `.env` (`dotenv`), diff (`diff`), commit messages (`gitcommit`), CSV (`csv`, `tsv`), gettext's PO files (`po`), HCL (`hcl`), STL (`stl`), PIO assembly (`pio`), Common Lisp (`commonlisp`), Emacs Lisp (`elisp`), other Lisps (`lisp`) | None built in; one can be set with `command` | | |
| XML (`xml`) | LemMinX | Download from GitHub (a native program, no Java needed) | No |

A language added by an extension can bring its own server (see [extensions.md](extensions.md));
an entry for that language in the `lsp` settings wins over the extension's.

For JSON, comments are errors in `.json` files but not in `.jsonc` files. Schemas named in a file
(`$schema`) are used only when they are local files; schemas on the network are not fetched, so
opening a file never contacts an address written in it. The same holds for XML: LemMinX is
started with `xml.downloadExternalResources.enabled` set to false, so the schemas and DTDs a
document names on the network are not downloaded.

## Trust

Some servers run code from the project just by being started in it: build scripts, `mix.exs`, a
LaTeX build. These are marked "Waits for trust" above. A server for a language that is not in the
table, set up by you with `command`, also waits. Such a server starts only once the project
folder is trusted.

The first time one of these servers is needed, Wye asks "SERVER runs code from this project. Do
you trust its authors?" with these answers:

- **Not now** (selected first, so that a stray Enter does not say yes). The server does not start.
- **Trust this folder.**
- **Trust every project in PARENT**, offered when the parent folder is inside your home folder
  but is not the home folder itself.

The answer is kept in `trusted.json` in the configuration folder. A folder is trusted when it, or
a folder above it, is in that list. Help > Trust This Folder… asks again. Until then, the
Language Servers list shows "waiting for trust" for the server.

A `command` you set for a language in the table keeps that language's trust rule: a custom clangd
command, for example, still starts without trust.

## Getting the servers

For each server, Wye looks in this order:

1. A working copy in your `PATH`. Wye also searches `/opt/homebrew/bin`, `/usr/local/bin`,
   `~/.cargo/bin`, `~/.local/bin`, `~/go/bin`, `~/.asdf/shims`, `~/.local/share/mise/shims`,
   `~/.ghcup/bin`, `~/.elan/bin` and `~/.opam/default/bin`. Where the server can print its
   version, Wye checks that it runs: rustup, for example, leaves a `rust-analyzer` in `PATH` that
   only says it is not installed. On macOS, the stubs in `/usr/bin` are skipped when the developer
   tools are not installed.
2. A copy Wye downloaded before.
3. A new download, if `download_language_servers` is on.

Servers marked "Not downloaded" or "Comes with" above are only looked for; when missing, the
Language Servers list says how to install them.

Downloads go to `servers/<name>/` in the data folder. The data folder is `$WYE_DATA_DIR`, else
`$WYE_CONFIG_DIR/data` when `WYE_CONFIG_DIR` is set, else `$XDG_DATA_HOME/wye`, else
`~/.local/share/wye`. You can delete the `servers` folder at any time; Wye downloads again when
needed.

How downloads behave:

- **Checked before they run.** Archives from GitHub and Node.js from nodejs.org must match the
  SHA-256 their publisher lists; without one they are not used. npm checks its own packages, and
  installs them without running their install scripts.
- **Not the newest release.** Nothing published in the last three days is used, so that a
  tampered release has time to be noticed.
- **No waiting for the network twice.** A downloaded server starts at once. About once a week Wye
  looks for a newer version in the background, used from the next start. The last two versions
  are kept.
- **Node.js** 22 or later is taken from your system when present (the program itself, not a
  version manager's shim). Otherwise Wye downloads the current Node.js into
  `servers/node/` of the data folder.
- `curl`, `tar`, `gzip` and `unzip` (or `bsdtar`) do the work.

Set the environment variable `WYE_IGNORE_INSTALLED_SERVERS` to skip the copies in `PATH` and use
the downloaded ones. Servers that come with a language's own tools (Haskell, OCaml, Lean, Gleam,
R, Roc, Ruby, Zig, Go, assembly, Java, Kotlin, Scala, C#, F#, Swift, Nim, Ada, Terraform,
OpenSCAD) are still taken from `PATH`.

## Settings

These keys go in `settings.json` in the configuration folder. See [settings.md](settings.md) for
where it is and how it is read.

```jsonc
{
    // Format the file with its language server when saving. Default: false.
    "format_on_save": false,

    // Types and parameter names shown in the text. Default: false.
    "inlay_hints": false,

    // The Problems view lists warnings as well as errors; false: errors only. Default: true.
    "diagnostics": { "include_warnings": true },

    // Colors from the language server on top of the grammar's. Default: true.
    "semantic_highlighting": true,

    // The other uses of the name at the cursor, tinted. Default: true.
    "document_highlights": true,

    // A server's notes above a line ("3 references", "Run test"). Default: true.
    "code_lens": true,

    // The server formats as you type its trigger characters (";", "}"...). Default: true.
    "format_on_type": true,

    // Download missing servers into the data folder. false: use only what is in PATH
    // or was downloaded before. Default: true.
    "download_language_servers": true,

    // Per language. "format_on_save" here wins over the general value.
    // Other keys of "languages" are described in settings.md.
    "languages": {
        "c": { "format_on_save": true },
        "python": { "format_on_save": false },
    },

    // Per language, by its settings name (see the table of default servers).
    // Every key is optional.
    "lsp": {
        "c": {
            // false: no server for this language. Default: true.
            "enabled": true,
            // The program and its arguments, replacing the default server.
            // Default: the server in the table above.
            "command": ["clangd", "--log=error", "--clang-tidy"],
        },
        "rust": {
            // Sent as they are, with workspace/didChangeConfiguration, and as the
            // answer to workspace/configuration. Default: none (JSON and CSS have
            // built-in values).
            "settings": {
                "rust-analyzer": { "check": { "command": "clippy" } },
            },
        },
        "python": {
            // Sent as they are with the initialize request. Default: none.
            "initialization_options": {},
            // More servers for the language, at most 8, each with the keys above (but this
            // one) and "features", what it is asked first for. Default: none.
            "additional_servers": [
                {
                    "command": ["ruff", "server"],
                    // completion, hover, signature_help, definition, type_definition,
                    // implementation, references, symbols, rename, formatting,
                    // inlay_hints, semantic_tokens, highlights, code_lens, links, folding,
                    // selection, hierarchy, colors, linked_editing, inline_completion.
                    // Default: [] (only what the other servers of the file lack). Code
                    // actions, completions and hover come from every server.
                    "features": ["formatting"],
                    "settings": {},
                },
            ],
        },
        // A language without a default server (YAML here, or Julia with LanguageServer.jl:
        // ["julia", "--startup-file=no", "-e", "using LanguageServer; runserver()"]) gets one
        // only with "command". It waits until the folder is trusted.
        "yaml": { "command": ["yaml-language-server", "--stdio"] },
        // Arduino's own server instead of clangd, for sketches: it needs arduino-cli, its
        // configuration file and the board (FQBN), and runs clangd itself.
        "arduino": {
            "command": ["arduino-language-server", "-cli", "arduino-cli", "-cli-config",
                        "/path/to/arduino-cli.yaml", "-clangd", "clangd",
                        "-fqbn", "arduino:avr:uno"],
        },
    },
}
```

Notes:

- `command` is a list of words: the program first, then its arguments. A program without a `/`
  is searched in `PATH` and the folders listed above. When it is not found, the language has no
  server; nothing is downloaded for it.
- Changing the `lsp` settings restarts the servers.
- `View > Toggle Inlay Hints` changes `inlay_hints` for the current run only; the settings file
  is not written.

## How it works

- Servers are started from the project folder, one per language and per entry of
  `additional_servers`, and only once a file of that language is open.
- **Several servers for a file.** Each server of the language gets the file. Its problems are
  those of every server, together. Each request goes to one server: an additional server whose
  `features` name it first, else the language's own server if it offers it, else an additional
  server without `features` that does. Code actions are an exception: every server of the
  file that offers them is asked, each with the problems it reported there, and Cmd+. lists
  them together once all have answered, the file's own server's first, each named with its
  server when there are several; the one you choose goes back to the server that offered it.
  Completion and hover are the other: every server that offers them is asked (but an
  additional server whose `features` leave them out), four at most. The completion menu
  opens with the first answer that has something and takes in the others as they come, sorted
  as one list; the item you choose is resolved by the server that offered it. The hover box
  shows what each server says, the file's own server's first, one under the other.
  So pyright with ruff for formatting, and the code actions of both, is
  `"python": { "additional_servers": [ { "command": ["ruff", "server"], "features":
  ["formatting"] } ] }`. The status bar names them all, "pyright + ruff". Like any
  server Wye does not know, an additional one starts only in a trusted folder.
- **Folders added to the project** (File > Add Folder to Project…) are workspace folders of the
  project's servers that take them: they are named at the start, and told when they come and go
  (`workspace/didChangeWorkspaceFolders`). For a server that does not take workspace folders,
  the files of an added folder go to an instance of their own, started in that folder.
- Wye sends only what changed in a file, not the whole text, as you type.
- A problem that arrives late still lands on the right text, and then moves with your edits.
- When a server crashes, its pending requests fail, its problems are cleared, and it is started
  again after 1, 2, 4… seconds, with the current text of the open files. After five crashes in
  three minutes Wye stops trying; Restart Language Servers starts it again.
- Format on save: the file is written when the formatter has answered, or after two seconds
  without an answer; an answer after that is ignored. Quitting does not wait for the
  formatter. A file that changed on disk while the answer was awaited is not written: Save
  asks about it, as about any change on disk (see [Editing](editing.md#saving)).
- Semantic colors and inlay hints are asked for a quarter of a second after typing stops. Inlay
  hints are asked for the visible rows and a margin around them. Code lenses, links and folding
  ranges are asked for 0.4 s after typing stops, the uses of a name 0.15 s after the cursor
  rests on it. An answer for text that has changed since is dropped.
- Servers that ask to watch files (`workspace/didChangeWatchedFiles`) are told about the changes
  that match their patterns, never about what changes inside `.git`.
- Servers that only report problems when asked (TypeScript 7) are asked after each pause in
  typing.
- In a shared project, a guest's hover, completion and go to definition are answered by the
  host's servers (see [collaboration.md](collaboration.md)).

## Limits

- The Problems view is made again whole when what it lists changes (a file, a severity or a
  message), not excerpt by excerpt: where it was scrolled is kept, folds and expanded excerpts
  are not. It lists at most 2000 places. Information and hints are never listed. Checked with
  the scripted server of `make smoke-lsp`, not with a real one.

- Problems, code actions, completions and hover come from every server of a file; signature
  help and the other requests come from one server each. Completions and hover ask four
  servers at most. An item two servers both offer is listed twice.
- Whether a server takes workspace folders is known once it has started: a file of an added
  folder opened before the project's server is ready gets an instance of its own even if it
  would have taken the folder.
- Files over 16 MB get no language server; files over 400 KB keep the grammar's colors only.
- ELP is chosen for the Erlang found on your system; a project on another major version may need
  `command`.
- There is no command to update servers at once: delete their folder in `servers/`.
- Undo reverts the text of a change, not the files it created, renamed or deleted: those are
  brought back from the Trash or renamed by hand. A folder is not replaced by a file or by
  another folder, even with `overwrite`.
- A line's code lenses are one row of text: several are written one after the other, and a
  click on the row lists them, it does not tell which one was under the pointer. Excerpts of
  several files show none.
- The colors a server finds are shown, not edited: a click on the square opens the color
  picker only where the text is a color a stylesheet could hold, and the server is not asked
  for other ways to write a color (`textDocument/colorPresentation`). In a stylesheet the
  squares are Wye's own, whatever the server says.
- Linked edits from a server follow two places: where it reports more than two, none is
  followed. The text typed is one word on one line; the server's own pattern for it
  (`wordPattern`) is not read. In HTML, XML, JSX and the like the pairs are found by Wye, and
  the server is not asked.
- Inline completions from a server are one line: of several lines offered the first is shown,
  and of several items the first that continues what is before the cursor. A snippet's tab
  stops are written as text. The server is not told which item was shown or taken
  (`command`), and there is no key to ask for the next one. Checked with the scripted server
  alone, not with one that signs in to a service, such as GitHub Copilot's.
- The server's folds and selection ranges are used only for languages without a grammar in Wye;
  their folds have no marks in the gutter.
- Only the project's own folder is watched for the servers, not folders added to the project,
  and a new file is reported as changed. A server with no file of its language open is not asked
  about a rename.
- In hover and completion documentation, a link opens a `file:` address in Wye (with `#L12`,
  at that line) or a web address in the browser; other kinds, such as `command:`, are refused.
  Inline code keeps one color; only code blocks are colored by their language, and only
  where Wye has its grammar. Signature help is plain text.
- Rename needs the server's index of the project; right after the first start, clangd may rename
  only what it already knows.
