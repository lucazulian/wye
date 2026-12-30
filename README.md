<img src="documentation/logo/fiume.svg" alt="Wye logo" width="96">

# Wye

A code editor written from scratch in C11, with real-time collaboration designed in from the
first line: the text buffer is a CRDT, positions are anchors, and every edit is a serializable
operation.

![Two panes on Wye's own sources, with the file tree](documentation/screenshots/editor.png)

Wye editing its own code: the file tree, `src/text/rope.c` and `src/text/buffer.h` side by side,
highlighted by tree-sitter.

| | |
| --- | --- |
| ![Project search](documentation/screenshots/search.png) | ![Markdown preview](documentation/screenshots/preview.png) |
| Project search: every match in one editable tab | A Markdown file and its preview |

| | |
| --- | --- |
| ![The git panel with a staged file and a commit message, and the changes since the last commit](documentation/screenshots/git.png) | ![A file compared with its saved version, split: the old text at the left, the new at the right](documentation/screenshots/compare.png) |
| [Git](documentation/git.md): the panel to stage files and commit, and the changes since the last commit, each one reverted or marked as reviewed on its own | [Compare](documentation/compare.md): two files, or a file and its saved version, the clipboard or a revision, unified or split |

| | |
| --- | --- |
| ![A program stopped at a breakpoint: threads, call stack, variables and breakpoints in the panel, the console in the dock](documentation/screenshots/debugger.png) | ![A merge conflict with each side tinted and the buttons that take one side, both or the base](documentation/screenshots/merge-conflict.png) |
| [The debugger](documentation/debugger.md), through the Debug Adapter Protocol: breakpoints, stepping, the call stack, variables, watches and a console | [A merge conflict](documentation/git.md#merge-conflicts): each side tinted and named, taken with a button, or resolved by the agent |

| | |
| --- | --- |
| ![Vim mode: the body of a function selected by lines with ViB, V-LINE in the status bar](documentation/screenshots/modal-editing.png) | ![A request file, and the answer to one of its requests in the dock](documentation/screenshots/http-client.png) |
| [Vim's or Helix's keys](documentation/modal-editing.md) over Wye's own: modes, operators and motions, text objects, registers, the command line | [The HTTP client](documentation/http-client.md): requests kept in a `.http` file, sent from the editor, the answer in the dock |

![A file with its coverage marks, the lines that did not run tinted, the percentages in the file tree and the status bar, and the Coverage tab](documentation/screenshots/coverage.png)

[Code coverage](documentation/coverage.md): the reports of `pytest --cov`, `cargo llvm-cov`,
`go test -coverprofile` and others shown beside the lines, with a summary per file.

![The changes of a pull request: its header, the sections, the files and the changes with their marks](documentation/screenshots/review-pull-request.png)

A pull request in the [review](documentation/review.md), from GitHub, GitLab or Bitbucket Cloud:
who wants to merge what, what its checks say, and its changes, each marked as reviewed on its
own.

| | |
| --- | --- |
| ![The discussion of a pull request](documentation/screenshots/review-pull-request-discussion.png) | ![A branch reviewed against main](documentation/screenshots/review-branch-review.png) |
| Its discussion: the description, the conversation, the threads and the checks | A branch since `main`, the same way: one change is read and left the list, a comment waits in the Discussion |

| | |
| --- | --- |
| ![Three agent threads, each in a worktree of its own; one asks before it runs make test](documentation/screenshots/agent-threads.png) | ![The list of threads: state, permission mode, branch, changes and activity of each](documentation/screenshots/agent-threads-overview.png) |
| [Agent threads](documentation/agent-threads.md), each in a git worktree of its own: one waits for a yes before a command, with the choice to always allow it in this project | Every thread at a glance: what it is doing, what it may run, its branch, what it proposed and when it last did something |

| | |
| --- | --- |
| ![A plan written in plan mode, with a comment on its first step and Revise, Proceed and Proceed in threads](documentation/screenshots/agent-plan.png) | ![A thread that delegated two tasks, and the two delegated threads at work beside it](documentation/screenshots/agent-delegate.png) |
| [A plan to review](documentation/agent-threads.md#plans-to-review) before anything changes: comments on its steps, sent back for a new version, then carried out | [Delegated threads](documentation/agent-threads.md#delegated-threads): an agent gives the parts of its work that do not depend on one another to threads of its own, which run at once |

![An agent followed: the editor went to the lines it wrote, tinted, marked in the gutter and labelled AGENT](documentation/screenshots/agent-follow.png)

[Following the agent](documentation/ai-agent.md#following-the-agent): with Follow on, the
editors go to each file the agent reads or writes, whichever agent it is, Wye's own or an
external one such as Claude. The lines it reads or writes are tinted, with an `AGENT` label
that says which, and what it wrote is marked in the gutter until the change is accepted or
rejected.

![The Browser tab beside the conversation: the page an agent opened, live, with Take Over, Screenshot, Record and Open in the System's Browser](documentation/screenshots/agent-browser.png)

[The agent on the web](documentation/agent-browser.md): Wye Agent reads a page by its address,
searches, and drives a browser of its own (Chrome, Chromium, Edge or Brave, already installed),
which the Browser tab shows as it works. Every site is asked about once, or allowed and denied
by rule; you can take the page over to sign in and hand it back, and record what it does.

![A Markdown file and its preview to the side: a footnote, formulas and a flowchart](documentation/screenshots/markdown-preview.png)

[The Markdown preview](documentation/previews.md#markdown-preview), to the side of the text it
follows as you type: footnotes numbered and gathered at the end, formulas in LaTeX written
with the characters Unicode has for them, and diagrams written in Mermaid, drawn: flowcharts,
sequence, class, state and entity diagrams, Gantt, pie and other charts, mind maps and the rest.

![A sequence diagram with numbered messages and a note, and a pie chart with its legend](documentation/screenshots/mermaid.png)

![A Jupyter notebook as its cells: Markdown, code with its run counts, printed text, a table and a chart](documentation/screenshots/notebook.png)

[A notebook](documentation/notebooks.md) as its cells, with the outputs kept in the file: what
was printed, a value and a picture. Cells run in a kernel started with the project's
interpreter.

| | |
| --- | --- |
| ![A DataFrame of a notebook's kernel as a table in the dock, under the notebook](documentation/screenshots/data-table.png) | ![An Excel workbook as a table: its first sheet, a date written as a date, its sheets below](documentation/screenshots/spreadsheet.png) |
| [A value viewed as a table](documentation/notebooks.md): a DataFrame of the kernel, or of a program stopped in the debugger, a page at a time | [A spreadsheet](documentation/spreadsheets.md): Excel and OpenDocument workbooks and CSV files as tables, read-only |

![A Python file cut into cells, the packages of the project's environment in the dock and the interpreter in the status bar](documentation/screenshots/python.png)

[Python](documentation/python.md) with the project's own interpreter, named in the status
bar: a file cut into cells by `# %%` lines, each with a ▶ that runs it in a console, and the
packages of the environment with the versions that can be upgraded.

![Docker containers as a graph by Compose project: links coloured by the kind of service they lead to, live CPU and memory on each card, a minimap](documentation/screenshots/containers.png)

[The Docker containers](documentation/containers.md) of the machine as a graph: a box per
Compose project, the links between containers coloured by what they lead to (database, cache,
broker, proxy), live CPU and memory on each card. A card's detail has charts of both over the
last minutes; logs, shells and Compose commands open in a terminal.

![Podman's containers as a graph: a pod and a Compose project as boxes, live CPU and memory on each card](documentation/screenshots/podman.png)

[Podman's containers](documentation/podman.md) in a tab of their own, drawn as Docker's are: a
box per pod and per Compose project. Wye finds Podman's socket, or asks the `podman` program for
a running machine's, or starts `podman system service` for as long as the tab is open.

![A Kubernetes cluster as a graph by namespace: Ingress, Services and workloads linked, a Deployment in CrashLoopBackOff selected and its pods in the dock](documentation/screenshots/kubernetes.png)

[A Kubernetes cluster](documentation/kubernetes.md) as a graph, read only, through `kubectl`:
a box per namespace, the links from an Ingress to its Services and from a Service to the
workloads it selects, each card coloured by its health and saying why one fails. The detail
of the selected card lists its pods and events; logs, `describe` and YAML open in a terminal.

| | |
| --- | --- |
| ![A gear drawn from a binary STL file](documentation/screenshots/3d-model.png) | ![An STL file in its text form, colored, and its model in the pane to the right](documentation/screenshots/3d-model-text.png) |

[3D models](documentation/3d-models.md) drawn from their STL files, binary or text: turned
with the pointer, zoomed, seen from each side. A file in the text form is text first, and the
model is its preview, drawn again as the text changes.

| | |
| --- | --- |
| ![A KiCad board with a microcontroller, three pin headers and their tracks](documentation/screenshots/circuit-board.png) | ![The text of a KiCad board, and the board in the pane to the right](documentation/screenshots/circuit-board-text.png) |

[Circuit boards](documentation/circuit-boards.md) drawn from their Gerber, drill and KiCad
files: one layer or the whole board, from above or from below, with kinds of layer hidden and
shown. A board's file is text first, and the board is its preview, drawn again as the text
changes.

| | |
| --- | --- |
| ![The bytes of a PNG file in the hex editor: offsets, hexadecimal digits and characters](documentation/screenshots/hex-editor.png) | ![Project Statistics on Wye's sources: lines of code, files, size, languages, folders and the longest files](documentation/screenshots/project-statistics.png) |
| [The hex editor](documentation/hex-editor.md): a file's bytes changed one at a time, saved and undone | [Project statistics](documentation/project-statistics.md): what the project, or one folder, is made of |

| | |
| --- | --- |
| ![clangd on Wye's sources: the completions of a name half typed, with where each comes from, and the problem in the status bar](documentation/screenshots/language-servers.png) | ![A shell in the dock under a file: ls, wc and git log](documentation/screenshots/terminal.png) |
| [Language servers](documentation/language-servers.md): completion, diagnostics, navigation, rename and formatting, here from `clangd` | [The terminal](documentation/terminal-and-tasks.md) in the dock, with tasks and the ▶ that runs a test from the gutter |

| | |
| --- | --- |
| ![The panel of data sources and a table of a PostgreSQL database as a grid](documentation/screenshots/data-sources.png) | ![A field added to a struct, and the change it calls for in the function below offered as ghost text](documentation/screenshots/edit-predictions.png) |
| [Data sources](documentation/data-sources.md): PostgreSQL, MySQL, SQL Server and SQLite, tables as grids, a SQL console and query plans | [Edit predictions](documentation/edit-predictions.md): the next edit, from a model on your machine, taken with Tab |

| | |
| --- | --- |
| ![A comment typed above an empty place, and the three lines of the function it calls for offered as ghost text under it](documentation/screenshots/edit-prediction-lines.png) | ![The list of key bindings narrowed to the actions about lines: each action with its keys, and where the keys come from](documentation/screenshots/key-bindings.png) |
| [Edit predictions](documentation/edit-predictions.md): whole lines a prediction adds are ghost text where they would go | [Key bindings](documentation/keymap.md): every action and its keys in one list, changed by pressing the new keys; the keys of VS Code, JetBrains or Sublime Text as a base |

| | |
| --- | --- |
| ![A shared project seen by its host: the invitation, the two people, and the guest's selection in the file](documentation/screenshots/collaboration.png) | ![A folder of another machine opened over ssh: a file of it and a terminal there](documentation/screenshots/remote-development.png) |
| [Collaboration](documentation/collaboration.md): a project shared through a relay that sees no text, each person's cursor and selection in the file | [Remote development](documentation/remote-development.md): a folder over ssh or in a container, its files and its shell |

| | |
| --- | --- |
| ![A board stopped at a breakpoint through gdb: the processor's registers and the fields of a peripheral's register in the panel](documentation/screenshots/embedded.png) | ![The card of an update: the new version and what changed](documentation/screenshots/update.png) |
| [Boards and microcontrollers](documentation/embedded.md): a program debugged through gdb and a probe, with registers and peripherals | [Updates](documentation/updates.md): told of a newer release, or of new commits |

| | |
| --- | --- |
| ![A sentence dictated into a file, and Dictating in the status bar](documentation/screenshots/voice-input.png) | ![The window being recorded: REC with the time, pause and stop in the status bar](documentation/screenshots/recording.png) |
| [Voice input](documentation/voice-input.md): dictation and spoken commands, through Whisper on your machine | [Screen recording](documentation/recording.md): the window or a tab as a video, with the microphone |

| |
| --- |
| <img src="documentation/screenshots/menu-bar-icon.png" width="241" alt="Wye's icon in the menu bar with the number 3, and its menu: a thread that asks, one that failed, one that is done, two windows, New Window, Open Folder, Open Recent, Quit Wye"> |
| [Menu bar icon](documentation/menu-bar-icon.md): on macOS, the agent threads that want you and the windows, from any application |

The pictures of the review are of the stand-in for GitHub that the tests use, those of the
threads and of the agent followed of the scripted model, that of the notebook of a file whose
outputs were saved by a real kernel, that of Python of a scripted interpreter, those of
Docker, Podman and Kubernetes of a scripted Docker, podman and kubectl, that of the debugger of
a scripted debug adapter, that of the HTTP client of a server of the tests; those of data
sources, edit predictions, the board, remote development, voice input and recording are of the
stand-ins of the tests too (a scripted PostgreSQL, model, gdb, ssh, Whisper and encoder), that
of language servers of the real `clangd`, that of collaboration of two Wyes and a relay on one
machine, that of the icon in the menu bar of the icon and the menu as macOS draws them, on a
plain ground instead of the desktop; the first three and those of git, Compare, the hex editor, Project Statistics and the
terminal are of a copy of Wye's own sources
(`make screenshots` takes them all again on macOS).

### Agents in worktrees, under control

Several agents work on one repository at once, each in a git worktree of its own on a branch
`wye/NAME-...`. What each may do is chosen per thread: ask before every command, run commands on
their own in a sandbox that lets them write only in their worktree (and commit on their own
branch, nothing else of the repository), or plan without changing anything. Rules of yours let
`make test` run without asking and refuse `git push` in every mode. When a thread is done, its
branch is reviewed in the same window, then merged, squashed, or pushed with a pull request.
In plan mode the agent writes its plan as a document you comment on, step by step, before you
say Proceed; an agent can also delegate parts of its work to threads of its own, which run at
the same time and come back with their results.
Scripts and other agents drive it all through `wye ctl`:

```sh
id=$(wye ctl new --worktree fix-parser "Fix the off-by-one in src/parser.c")
wye ctl wait "$id" --timeout 900
wye ctl diff "$id" > fix.diff
```

See [Agent threads](documentation/agent-threads.md).

The editor, its languages, project search, the terminal and git are complete. The debugger,
network collaboration, the AI agent, edit predictions, extensions, the review, data sources and
containers are built and tested by machine, some not yet with a real counterpart (see
[State](#state)). Today Wye is a code editor with a project workspace:

- **Editing**: multiple cursors, find and replace, soft wrap, folds, inlay hints, panes and tabs
  that can be split, dragged and pinned, preview tabs for files opened by one click, settings,
  keymap, themes and icon themes in files, a list of the themes that shows the one selected
  before it is chosen (View > Theme…), and a Settings tab that writes `settings.json` with
  its comments kept. In the text: indent guides, brackets colored by
  depth (`colorize_brackets`), diagnostics written in the line (`diagnostics.inline`), squares
  of color beside the colors of a stylesheet, a minimap whose band is dragged to scroll
  (`minimap.show`), and the matches of
  find and the diagnostics marked on the scroll bar. Bookmarks on lines, kept per project
  ([Bookmarks](documentation/bookmarks.md)); a color picker for colors written in the text
  ([Color picker](documentation/color-picker.md)); a hex editor for a file's bytes
  ([Hex editor](documentation/hex-editor.md), `hex_editor.bytes_per_row`). Autosave (`autosave`), the tabs by when
  they were last used (Ctrl+Tab), the rules of `.editorconfig` files, HTML, XML and JSX tags
  closed and renamed in pairs as they are typed, and Emmet abbreviations. Files that are not
  UTF-8 (Latin-1, Windows 1252, UTF-16 and others) are read and written as they are, with
  Reopen with Encoding and Save with Encoding (see [Encodings](documentation/encodings.md)).
  Quitting asks nothing: unsaved changes and untitled tabs are kept and come back at the next
  start, also after a crash ([Hot exit](documentation/hot-exit.md), `hot_exit`). Macros: what
  is done at the keyboard recorded, played back, saved by name and bound to a key
  ([Macros](documentation/macros.md)). Vim's or Helix's keys over Wye's own, off by default:
  operators and motions, Visual mode, registers, `.`, macros and a `:` command line, or
  selections first with Helix's goto, match and space keys
  ([Modal editing](documentation/modal-editing.md), `modal_editing`).
- **Accessibility**: the window described to a screen reader as a tree of regions, controls,
  lists, tables and the text of the editors (VoiceOver on macOS; Orca on Linux, through AT-SPI
  over a D-Bus client of Wye's own), what happens away from the cursor announced (a diagnostic,
  the match of a search, a save, an agent's answer), every region and control reached with the
  keyboard (Alt+F6, Alt+F7, Shift+F10 for the context menu), Read as Text for what is not
  text, and short sounds for a line with an error, a warning, a breakpoint or a fold. Built and
  checked by tests, not yet heard by a person with a screen reader
  ([Accessibility](documentation/accessibility.md), `accessibility`).
- **Code coverage**: reports the language's tools write (LCOV, Cobertura XML, Go cover
  profiles) shown beside the lines, on the scroll bar, in the file tree, the status bar, a
  summary tab and the review's changed lines; Run with Coverage on a test's ▶ for Python, Rust
  and Go, and tasks that name the report they write. Wye measures nothing itself
  ([Code coverage](documentation/coverage.md), `coverage`).
- **Languages**: syntax highlighting, folding, outline (panel, breadcrumbs, sticky lines) and
  indentation from tree-sitter for C, C++, Arduino sketches, Objective-C, Rust, Java, Kotlin, Scala,
  C#, F# (and its signature files), Swift, JavaScript, TypeScript, TSX, Python, PHP, Elixir, Erlang,
  Go (and `go.mod`), Zig, Ruby, Perl, AWK, R, Julia, Nim, Elm, Ada, Prolog, Lua, Clojure, Racket,
  Common Lisp, Emacs Lisp, the other Lisps (Scheme, Fennel, Hy, LFE, Arc), Nix, Gleam, Roc,
  Haskell, OCaml, Lean, Bash, HTML, XML, DTD, CSS, SCSS, Less, Dockerfile, Caddyfile, Makefile,
  CMake, JSON (and JSON Lines), YAML, TOML, INI, `.env` files, CSV and TSV, gettext's PO files,
  Protocol Buffers, GraphQL, HCL and Terraform, OpenSCAD, STL (text), STEP and IFC (text),
  Raspberry Pi Pico PIO assembly, Markdown (and Livebook's `.livemd`), LaTeX, SQL, diffs and
  patches, git commit messages, assembly and tree-sitter queries.
  Completion, diagnostics (and all of the project's in one editable Problems view that
  follows the servers), navigation, call and type hierarchies, rename, formatting, code
  lenses, links, colors, linked edits, inline completions and the uses of a name from
  language servers, which Wye downloads by itself; several servers for one language, whose
  completions and hover are shown together, and folders added to the project, are supported. Spell
  checking of comments, strings and text, with the system's word lists.
- **Windows**: one Wye holds any number of windows. Several windows on one project share
  its documents, language servers and git state; a tab moves to a window of its own or to
  another window, `wye PATH` reaches the Wye that runs, and the whole set of windows comes
  back at the next start ([Display](documentation/display.md#windows)). On macOS an
  [icon in the menu bar](documentation/menu-bar-icon.md) counts the agent threads that want
  you and lists them, the windows and what opens another.
- **Project**: file tree (move, copy, duplicate, drag and drop; sizes on disk beside each
  entry, on request), fuzzy file finder (`path:line` opens at the line), project
  search and replace in one editable tab, image, Markdown (with footnotes, formulas written
  as Unicode text and Mermaid diagrams of every kind but ZenUML), SVG and PDF previews, the receipts of the Agenzia delle Entrate (`.rel`) as the text
  they print, spreadsheets (`.xlsx`, `.xls`, `.ods` and CSV) shown as tables, printed
  circuit boards drawn from their Gerber, drill and KiCad files, and 3D models drawn from
  their STL files, turned with the pointer.
- **Tools**: a terminal (search in the output, lines laid out again on resize, sixel and kitty
  pictures), tasks, tests run from the gutter (Python, Rust, Go, JavaScript and TypeScript with Jest or Vitest) with their results, git (staging by change or line, commits and amend, branches, stashes, the log
  with its graph, conflicts solved in the file, blame; with folders added to the project, the
  repository of the folder selected or in front), a review of a change
  against any base with comments, which the agent explains and reviews with you, two arbitrary
  files compared side by side or in one column, a debugger (Debug Adapter Protocol), Python
  (the project's interpreter found and used by the language server, tests, debugger and
  terminals; environments and packages; `# %%` cells run in a console; Extract Method, Change
  Signature and Move, inspections with quick fixes, live and postfix templates, all without a
  language server), Jupyter notebooks
  (shown as cells and run in a Python kernel, with DataFrames, arrays and lists viewed as
  tables, from a kernel or from the debugger), boards
  and microcontrollers (a serial monitor, UF2 firmware flashed over USB from a task, debugging
  through gdb and a probe with registers and peripherals), PostgreSQL
  data sources (a Database panel, table grids whose cells and rows can be changed and
  submitted, CSV, TSV and JSON files imported into a table, SQL consoles, query plans as a
  tree compared with the plan before), an
  HTTP client for `.http` request files, and the Docker containers of the machine as a graph by
  Compose project, with their links, stats, logs, shells and actions, and Podman's in a tab of
  their own, by pod and Compose project; a Kubernetes cluster as a
  graph by namespace, read only through kubectl, with health, pods, events and logs; statistics of the project
  or a folder (languages, lines of code, comments, folders, the longest files). Wye says when
  a newer release, or new commits of `main`, exist ([Updates](documentation/updates.md)); it
  installs nothing. It also says when its own logs, downloads and history take more than a
  limit, and removes them when asked ([Clean up files](documentation/clean-up.md)).
- **Working with others and with models**: a folder shared over the network through a relay
  that cannot read the traffic, a remote folder edited over ssh or inside a container
  (`wye-host` on the far side), an AI agent that follows the project's rules file
  (`AGENTS.md`, `CLAUDE.md`...; setting `ai.project_rules`) and proposes multi-file changes,
  deletions and renames reviewed hunk by hunk, with Anthropic, Gemini or a local model at the
  effort of reasoning you choose (with MCP servers, local or at an address with OAuth, each tool
  asked, allowed or denied, loaded on demand, MCP Apps' views in the browser, pictures made by
  `generate_image`, and external agents), which
  the editors can follow from file to file as it works (`agent-follow`, setting `ai.follow`);
  pictures, PDF files and, for external agents, any other file attached to a message; Word,
  Excel, PowerPoint (also 97-2003), OpenDocument, EPUB and RTF documents and ZIP archives
  attached as their text;
  @-mentions of files, symbols, threads, rules and web pages, slash commands, a library of your
  own rules, profiles of the tools it is offered, checkpoints that put the files back as
  they were before a message, and long threads compacted into a summary the model goes on
  from; the conversation searched with the find bar, messages pinned to come back to, and
  every thread, open or closed, searched for a message; an inline assistant that rewrites a
  selection or writes a
  terminal command from a description; pages fetched and the web searched by the agent, and a
  browser it drives and you watch, each site asked about, allowed or denied
  ([The agent on the web](documentation/agent-browser.md)),
  edit predictions from a local model, voice
  input (dictation and spoken commands through Whisper on the machine), and extensions in
  WebAssembly that bring languages, themes, icon themes and commands.

## State

What each part has been checked with. "Scripted" means a stand-in from `tests/` that plays the
other side of the protocol, so the outcome is the same on every run.

| Part | Documentation | State |
| --- | --- | --- |
| Text buffer (CRDT), rendering | | done |
| Editing, panes, tabs, the workspace | [Editing](documentation/editing.md), [Display](documentation/display.md), [Projects and files](documentation/projects-and-files.md) | done, needs more everyday use; saving checked with unit, property and application tests and a mutation run, a failed write by making each system call of it fail in turn (a real full disk was not tried) |
| Several windows in one process | [Display](documentation/display.md#windows), [Projects and files](documentation/projects-and-files.md#windows-and-processes) | built; windows on one project, tabs moved between them, the session's set of windows and `wye PATH` reaching the running process checked with unit, property and application tests, a fuzz target and `make smoke-windows`, all on hidden windows; `wye -w PATH`, with a Wye running and with none, by `make smoke-windows` only. The Dock menu, opening from the Finder, where windows come back on screen and several displays have no test and were not yet tried by a person; nothing run on Linux beyond the headless tests |
| Menu bar icon (macOS) | [Menu bar icon](documentation/menu-bar-icon.md) | built; the menu's contents, the count and what its items do checked with application tests on hidden windows, which show no icon; the icon, its number and its menu as the system draws them seen in the picture `make screenshots` takes; on Linux, where there is no icon, only the setting is read; the icon in a light bar, its menu opened with the mouse and VoiceOver on it not yet tried by a person |
| Accessibility | [Accessibility](documentation/accessibility.md) | built, not yet heard by a person with a screen reader. The tree, its comparison and the text queries checked with unit and property tests, a fuzz target and a mutation run; what the window declares, the keyboard commands and the announcements with application tests and `make smoke-a11y`, on hidden windows that publish nothing. The macOS bridge compiles and is run by no test. Linux (AT-SPI): the D-Bus messages, the answers and the signals checked with unit tests and a fuzz target, the connection against both buses played by a test; never run with a real bus or Orca, and the file that joins it to the window is not compiled by CI. Sounds: their samples and which a line plays checked by tests; never heard, as hidden windows play nothing |
| Hot exit | [Hot exit](documentation/hot-exit.md) | built; kept texts checked with unit and property tests, a fuzz target and a mutation run, what comes back with application tests, and a Wye killed and started again with `make smoke-hot-exit`, all on hidden windows. Not yet used day to day; a full disk and a machine losing power were not tried |
| Syntax | [Languages](documentation/languages.md) | done |
| Language servers | [Language servers](documentation/language-servers.md) | done; colors, linked edits and inline completions from a server are tested with a scripted one only |
| Project search and multibuffer | [Search](documentation/search.md) | done |
| Terminal and tasks | [Terminal and tasks](documentation/terminal-and-tasks.md) | done, needs hands-on use |
| Git | [Git](documentation/git.md) | done; Wye's own commits still to be made with it |
| Debugger | [Debugger](documentation/debugger.md) | built; checked with a scripted adapter and `lldb-dap`, not yet on a real crash of Wye. Conditions, hit counts, logpoints, breakpoints on functions and data, changing variables, values under the pointer, the disassembly, child sessions and the console's history checked with the scripted adapter only |
| Python | [Python](documentation/python.md) | built; checked with a scripted interpreter, and by hand with cells in real Python 3.9, Python 3.15 and IPython consoles. Poetry, conda, pyenv, uv, pyright and debugpy only with scripted stand-ins |
| Python refactoring | [Python refactoring](documentation/refactoring.md) | built: Extract Method, Change Signature, Move, eight inspections with their fixes, live templates with contexts and Surround With, postfix templates; checked with unit, property and fuzz tests and application tests. Not yet compared by hand with PyCharm on real projects |
| Notebooks | [Notebooks](documentation/notebooks.md) | built; checked with a scripted kernel and a scripted debug adapter, and with `make jupyter` against a real ipykernel with NumPy, pandas and polars (not in CI). The debugger's table run once by hand with a real debugpy. Under the OpenGL renderer only its application tests were run, on macOS; Markdown cells are not rendered and HTML outputs are not shown |
| Mermaid diagrams | [Previews](documentation/previews.md#mermaid-diagrams) | built; every kind but ZenUML read and drawn, checked with unit, property and fuzz tests, mutation tested, with application tests through the text of the page and by looking at each kind in screenshots under Metal, and at some under OpenGL on macOS. Compared by eye with what Mermaid draws, not pixel for pixel |
| Spreadsheets | [Spreadsheets](documentation/spreadsheets.md) | built, read only; `.xlsx`, `.xls`, `.ods` and CSV read into a table, checked with unit, property and fuzz tests and application tests on files made by `tools/make_office_fixtures.py`. Not yet tried on many workbooks made by Excel or LibreOffice |
| Boards and microcontrollers | [Boards and microcontrollers](documentation/embedded.md) | built; the serial monitor and the UF2 flash checked with a scripted board, debugging with a scripted gdb and, by hand, with `arm-none-eabi-gdb` against a scripted gdb server; not yet with a real board or probe |
| Collaboration over the network | [Collaboration](documentation/collaboration.md) | built; checked with five processes on one machine, not yet between two networks. The cryptography is hand-written and not audited |
| AI agent | [AI agent](documentation/ai-agent.md) | built and tested with a scripted model; not yet run with a real one. @-mentions, slash commands, the rules library, profiles and checkpoints: built, checked with application tests against the scripted model. Compaction of long threads, by itself and when asked: built, checked with unit, property and application tests against the scripted model, whose summary is a fixed one; how well a real model's summary carries a long task is not known. Finding text in the conversation, pinned messages and the search of every thread: built, checked with unit and property tests and with application tests against the scripted model; the marks drawn were not compared pixel by pixel. Following the agent, with the marks and the `AGENT` label of what it reads and writes: built, checked with application tests against the scripted model and a scripted external agent that writes files on disk itself as Claude's adapter does; not yet with a real agent. PDF and other files sent as themselves: built, checked against the scripted model and a scripted external agent; not yet with a real model. Documents and ZIP archives sent as their text: built, checked with unit, property and fuzz tests on files made by hand, by Python and by macOS's TextEdit, and with application tests; not yet on files saved by Microsoft Office or LibreOffice. Gemini, reasoning effort and `generate_image`: built, checked with unit tests against services played on the loopback and with application tests; not yet with Google's or OpenAI's services. MCP at an address, OAuth, permissions per tool, tools loaded on demand and MCP Apps: built, checked with unit and fuzz tests against a scripted server and authorization server (the test as the browser) and with application tests on a scripted stdio server; not yet with a real remote server or identity provider, and no view was run in a real browser |
| Inline assistant | [Inline assistant](documentation/inline-assistant.md) | built; checked with application tests and the agent smoke target against the scripted model, not yet with a real one |
| EditorConfig | [EditorConfig](documentation/editorconfig.md) | built; checked with unit, property and application tests and a fuzz target |
| Encodings | [Encodings](documentation/encodings.md) | built: UTF-8, UTF-16 and seven single-byte encodings read and written without loss, Reopen with Encoding, Save with Encoding; checked with unit, property and application tests, a fuzz target and a mutation run, the tables against Python's codecs. Not yet tried by a person on files from other systems |
| Macros | [Macros](documentation/macros.md) | built; checked with unit, property and application tests, a fuzz target and a mutation run, on macOS; not yet in daily use |
| Modal editing (Vim, Helix) | [Modal editing](documentation/modal-editing.md) | built; checked with unit, property and application tests and a mutation run, on macOS; not yet in daily use, and the commands of either editor not all there |
| HTML tags and Emmet | [HTML tags and Emmet](documentation/html-tags-and-emmet.md) | built; checked with unit, property and application tests and fuzz targets, not yet in daily use |
| Agent threads | [Agent threads](documentation/agent-threads.md) | built: threads kept and listed with their state, mode, branch and changes, the branch each works on under its message box and on its tab (also a worktree its agent made with git, seen from the files it touches and the folders its commands go to), a worktree per thread whose commands can commit and whose branch is reviewed, merged or sent as a pull request here, commands with permission modes, rules and a sandbox, plans reviewed and commented before they are carried out, delegated threads that run at once, `wye ctl`; tested with scripted agents on macOS, the Linux sandbox by unit tests in a container, not on a Linux desktop, and not yet with a real agent |
| The agent on the web | [The agent on the web](documentation/agent-browser.md) | built: `web_fetch`, `web_search` (SearXNG, and services extensions bring, with Brave Search as the example), a browser the agent drives over the DevTools Protocol with its 14 tools, site rules asked, allowed and denied, the Browser tab with take over, pictures and recordings, `wye ctl browser`, and the same tools as an MCP server for external agents (`wye ctl mcp`). Checked with unit, property and application tests, fuzz targets and mutation runs against a scripted browser, model, search service and external agent (`make smoke-browser`), and with `make browser` against a real Chrome on pages served on this machine, on macOS. Not yet with a real model, a real external agent, Brave's own service, Edge, Brave or Chromium, a real browser on Linux, or the open web |
| Edit predictions | [Edit predictions](documentation/edit-predictions.md) | built and tested with a scripted model; not yet run with a real one |
| Screen recording | [Screen recording](documentation/recording.md) | built; checked with application tests against a scripted ffmpeg, and on macOS with AVFoundation and the real ffmpeg 9: files read back, 10 minutes with a pause in step to the millisecond, typing latency measured. Not yet on a Linux desktop, nor with a real microphone |
| Voice input | [Voice input](documentation/voice-input.md) | built; checked with a scripted whisper-server, with real ones and synthetic speech; not yet with a real microphone |
| Extensions | [Extensions](documentation/extensions.md) | done |
| Review | [Review](documentation/review.md) | built; checked on a temporary repository, not yet on a real 32-file branch |
| Review with the agent | [Review with the agent](documentation/review-agent.md) | built; checked with a scripted model, not yet with a real one |
| Pull requests | [Pull requests](documentation/hosting.md) | built; GitHub, GitLab (merge requests) and Bitbucket Cloud checked with scripted services (GitHub's REST and GraphQL, GitLab's REST v4, Bitbucket's REST 2.0), not yet against the services themselves |
| Compare | [Compare](documentation/compare.md) | built; checked with application tests, a smoke target and screenshots, not yet in daily use |
| Tests of JavaScript and TypeScript | [Terminal and tasks](documentation/terminal-and-tasks.md#run-buttons-in-the-gutter) | built; Jest and Vitest found from `package.json`, their JSON report read; checked with unit, property and fuzz tests, a mutation run and application tests on the commands Wye writes, and by hand once against Jest 29 and Vitest 3. Not yet used on real projects |
| Code coverage | [Code coverage](documentation/coverage.md) | built; the readers, merging, paths and marks checked with unit and property tests and a fuzz target, the interface with application tests, a Go run with coverage in `make smoke-tests`. Python's and Rust's commands are not run by any test; not yet used on a large project |
| Bookmarks | [Bookmarks](documentation/bookmarks.md) | built; checked with unit, property and application tests, a fuzz target and a mutation run, the mark looked at in screenshots under Metal; not yet in daily use |
| Color picker | [Color picker](documentation/color-picker.md) | built; reading and writing colors checked with unit and property tests and a mutation run, the popup with application tests and looked at in screenshots under Metal; not yet in daily use, not looked at under OpenGL |
| Hex editor | [Hex editor](documentation/hex-editor.md) | built; editing and undo checked with unit and property tests against a plain array and a mutation run, the tab with application tests and looked at in screenshots under Metal; not yet in daily use, not looked at under OpenGL |
| Data sources | [Data sources](documentation/data-sources.md) | built; PostgreSQL checked against a scripted server and PostgreSQL 18.6, SQLite against the real sqlite3; MySQL, MariaDB and SQL Server only against scripted servers; not yet with 1Password |
| Containers | [Containers](documentation/containers.md) | built; checked with a scripted Engine API (34 containers) and the real Docker |
| Podman | [Podman](documentation/podman.md) | built; checked with a scripted podman program and Podman API (unit, fuzz and application tests), and by hand against Podman 6.2.1 on macOS (a machine's socket, pods, a Compose-labelled project, links, stats, logs, stop and start); `podman system service` on Linux and `podman compose` not yet against a real Podman |
| Kubernetes | [Kubernetes](documentation/kubernetes.md) | built, read only; checked with a scripted kubectl (unit, property, fuzz and application tests, a smoke target), not yet against a real cluster |
| Settings editor | [Settings editor](documentation/settings-editor.md) | built; the file editing checked with unit and property tests and a fuzz target, the tab with application tests and a screenshot on macOS (Metal); no mutation run yet; not yet drawn under OpenGL or on Linux, nor in daily use |
| Project statistics | [Project statistics](documentation/project-statistics.md) | built; checked with unit, property and application tests, a fuzz target and screenshots on macOS (Metal and OpenGL), not yet on Linux |
| Circuit boards | [Circuit boards](documentation/circuit-boards.md) | built; checked with unit, property and application tests and a fuzz target on small hand-written boards, not yet on boards from real projects |
| 3D models | [3D models](documentation/3d-models.md) | built; the STL reader and the renderer checked with unit, property and mutation tests and a fuzz target, the tab with application tests on two small hand-written models on macOS (Metal); not yet on models from real projects, nor on Linux |
| Updates | [Updates](documentation/updates.md) | built; the answers read checked with unit, property and mutation tests and a fuzz target, Check for Updates, the status bar's item and the card with application tests against a scripted GitHub; the check made by itself at start and a request to the real GitHub not yet seen by a person |
| Clean up files | [Clean up files](documentation/clean-up.md) | built; what is measured, removed and kept checked with unit, property and mutation tests on folders made for the test, the About panel, the list and the warning with application tests; a clean up of a real configuration not yet done by a person |
| Application tests | [Application tests](documentation/testing.md) | assertions, named targets, runner, fixtures and controlled clock built; no golden images, no events through SDL, no record and replay |

Every page ends with a "Limits" section that says what the feature does not do.

## Documentation

The user documentation is in [documentation/](documentation/README.md), one page per feature,
each with its keys, menus and settings. Start from:

| Page | What it covers |
| --- | --- |
| [Building and running](documentation/building.md) | Dependencies, `make` targets, presets, the macOS app, Nix |
| [Command line](documentation/command-line.md) | Flags of `wye`, `wye-relay` and `wye-host`, environment variables |
| [Application tests](documentation/testing.md) | `make app-test`, and how to write a test of the editor |
| [Background work](documentation/background-work.md) | The thread pool, child processes and what closing a project does with them |
| [Settings](documentation/settings.md) | Where the files are, how they are read, every general setting |
| [Settings editor](documentation/settings-editor.md) | The Settings tab: every setting with a control and a search |
| [Keymap](documentation/keymap.md) | `keymap.json` and every default key |
| [Themes](documentation/themes.md) | Choosing a theme from the list with a preview, built-in themes, theme files, overrides |
| [Icon themes](documentation/icon-themes.md) | Wye's file icons, and icon themes that replace them |
| [Commands and menus](documentation/commands-and-menus.md) | The command palette, the menus, every action |

The other pages, one for each feature, are listed in
[documentation/README.md](documentation/README.md).

## Building

Needs a C11 compiler (clang or gcc), CMake 3.20+, Ninja and OpenSSL 3, used for TLS only. The
graphical application also needs SDL3, FreeType and HarfBuzz; without them only the headless
modules and tests are built. Working on Wye also needs `clang-format`, which formats every
change. tree-sitter and its grammars are vendored in `third_party/`. On
macOS the build takes Homebrew's `openssl@3` even when a newer `openssl` is linked; set
`OPENSSL_ROOT_DIR` to use another. Without Homebrew, `nix-build` builds the editor with Nix
(`default.nix`, see [Nix](documentation/building.md#nix)). The details are in
[documentation/building.md](documentation/building.md).

```sh
brew install cmake ninja pkg-config openssl@3 sdl3 freetype harfbuzz clang-format  # macOS
sudo apt-get install cmake ninja-build libssl-dev clang-format                      # Debian, Ubuntu
sudo dnf install cmake ninja-build openssl-devel clang-tools-extra                  # Fedora

make                 # build with ASan + UBSan             -> build/debug
make test            # unit tests + fuzz smoke tests under ASan/UBSan, then under TSan
make release         # optimised build without sanitizers -> build/release
make run FILE=path   # optimised build, open a file or folder -> build/release/wye
make bench           # frame times, typing, a large file, start-up and memory -> build/bench/report.txt
make app             # macOS: build/Wye.app, with its icon, for the Dock or /Applications
make app-test        # the application tests, tests/app/<area>/*.wye, in parallel (needs a display)
make screenshots     # macOS: every picture at the top taken again: the editor, the search, the previews, git, the debugger, the review, the agent, a notebook, Python and the rest
make smoke           # drive the app with scripted input under ASan + UBSan (needs a display)
make smoke-lsp       # the same for language server features, with a scripted server
make smoke-menus     # menu bar, context menus, file commands, switching project
make smoke-preview   # the image viewer, the Markdown preview and the SVG preview
make smoke-windows   # two windows on one project, a tab moved, `wye PATH` handed to the running Wye
make smoke-hot-exit  # unsaved changes and an untitled tab back after Wye is killed, and after a quit
make smoke-keycast   # the keystrokes overlay: keys shown, toggled, faded, its settings
make smoke-a11y      # the panels toured with a screen reader's tree: every control has a name
make smoke-search    # a replacement across 20 files, reviewed in one tab
make smoke-terminal  # a shell, vi, find in the output and a task
make smoke-tests     # Go tests run from the gutter: a failure, run again, results, coverage (needs go)
make smoke-git       # staging, commits and branches on a temporary repository
make smoke-review    # a branch reviewed: files marked, a comment, the guide, an edit through it
make smoke-compare   # wye --diff on two files: both layouts, an edit saved, the patch copied
make smoke-share     # two instances editing one file over a socket
make smoke-debug     # breakpoints, stepping and variables, with a scripted debug adapter
make smoke-gdb       # a board debugged through a scripted gdb: flash, registers, peripherals
make smoke-device    # a scripted board on USB: the serial monitor, a task that flashes it
make smoke-notebook  # a notebook run in a scripted kernel: outputs, an error, input, an interrupt
make smoke-collab    # relay, host and guest, with the relay hanging up four times
make smoke-remote    # a folder opened over a scripted ssh and in a scripted container
make smoke-agent     # a scripted model proposes a multi-file change, accepted hunk by hunk
make smoke-control   # a shell script drives a running Wye with `wye ctl`: a thread in a worktree
make smoke-browser   # an agent's browser, scripted: a site asked about, `wye ctl browser`, a video, `wye ctl mcp`
make smoke-predict   # edit predictions, with a scripted model in place of llama-server
make smoke-voice     # dictation and spoken commands, with a scripted whisper-server and a WAV file
make smoke-record    # the window and a tab recorded as videos, checked; 10 minutes kept in step
make smoke-ext       # an extension brings a language, a theme and commands
make smoke-db        # the Database panel, a table, a SQL console and query plans, against a scripted
                     # server; then SQLite (the real sqlite3), MySQL and SQL Server (scripted)
make smoke-containers  # the Containers tab against a scripted Docker: graph, stop, detail, logs
make smoke-kube      # the Kubernetes tab against a scripted kubectl: graph, watch, detail, logs, contexts
make collab-soak     # five processes typing at each other (DURATION=seconds)
make jupyter         # the notebook's kernel client against a real ipykernel (JUPYTER_PYTHON, or a venv in build/jupyter)
make pg              # data sources against a real PostgreSQL started for the run (initdb on the PATH)
make sqlite          # SQLite data sources through the real sqlite3 program (3.37 or later on the PATH)
make docker          # the Containers tab's engine against the real Docker, on a throwaway project
make browser         # the agent's browser against a real Chrome, Chromium, Edge or Brave (BROWSER=program)
make predict         # edit predictions against a real model (downloads 1.5 GB; MODEL=zeta-2.1: 5.1 GB)
make lsp             # check the language server client with the installed clangd
make dap             # check the debugger with the installed lldb-dap
make servers         # download every language server Wye knows and try it
make fuzz            # every fuzz target for 30 s (FUZZ_SECONDS=...)
make converge        # the long CRDT convergence run (DURATION=seconds, default one hour)
make properties      # every property test with 20 times its cases (PROP_SCALE=...)
make mutate SRC=src/text/rope.c FILTER=rope_   # mutation testing of one file (Python 3)
make coverage        # which lines the tests run: a table per file, build/coverage/html, lcov.info (clang)
make format-check    # lines changed since main (BASE=...) must be clang-formatted, as in CI
make werror          # the debug build with warnings as errors, as CI -> build/werror
make check           # format-check, werror, test, app-test and every smoke target, in turn
make ci-linux        # the Linux jobs of CI in a container: make test with clang, then gcc (Docker)
make ci-linux-shell  # a shell in that container (CI_CC=gcc for the gcc build)
make clean           # remove build/
```

## Using the editor

```sh
build/release/wye .                             # open a folder as a project
build/release/wye src/text/buffer.c             # open one file
build/release/wye --line 120 src/text/rope.c    # open a file at a line
EDITOR="wye -w" git commit                       # wait until the message's tab is closed
build/release/wye --diff old.c new.c            # compare two files
build/release/wye --demo-peer file              # a simulated second replica types along
build/release/wye --host /tmp/s file            # share a file with a second wye (--join /tmp/s)
build/release/wye-relay --port 4747             # a relay for collaboration over the network
build/release/wye-host --relay HOST:4747 .      # share a folder without a window; prints an invitation
build/release/wye --bench 10 big-file.c         # auto-scroll, print frame statistics
build/release/wye --bench 10 --bench-containers . # the Containers tab on 200 generated containers
build/release/wye --bench 10 --bench-type --bench-record file.c # typing while the window is recorded
build/release/wye --hidden --script s.txt .     # feed scripted input (for checks)
```

Cmd+P finds a file, Cmd+Shift+P lists every command (Ctrl in place of Cmd outside macOS).
Every command is a named action, reachable from the palette, the menus and the keymap; they are
all listed in [documentation/commands-and-menus.md](documentation/commands-and-menus.md), and
the default keys in [documentation/keymap.md](documentation/keymap.md). Every flag and
environment variable is in [documentation/command-line.md](documentation/command-line.md).

## Configuring the editor

Configuration is a few JSON files (comments and trailing commas allowed) in one folder: the
first of `$WYE_CONFIG_DIR`, `$XDG_CONFIG_HOME/wye` and `~/.config/wye`. Wye watches them and
applies a change within a second, without a restart. A missing key keeps its default, an
unknown key is ignored, a number out of range is brought into range, and a file that does not
parse is reported in the status bar.

![The Settings tab on its Editing group: the groups on the left, each setting with its key, a description, its control and a modified mark](documentation/screenshots/settings-editor.png)

[The Settings tab](documentation/settings-editor.md) (Wye > Settings > Settings Editor…) shows
every setting with a control, a one-line description and a search; `@modified` lists what your
file sets. A change is written into `settings.json` with your comments and layout kept, and
applies at once.

| File | What it holds | Opened by | Documented in |
| --- | --- | --- | --- |
| `settings.json` | Every setting; write only what you change | Cmd+, (`open-settings`), or the Settings tab (`open-settings-editor`) | [Settings](documentation/settings.md), [Settings editor](documentation/settings-editor.md) |
| `keymap.json` | Your key bindings, which win over the defaults; one key or a sequence of up to four. Wye > Settings > Key Bindings… (`edit-key-bindings`) changes them from a list, and `"base_keymap"` puts the keys of VS Code, JetBrains or Sublime Text under them | `open-keymap` | [Keymap](documentation/keymap.md) |
| `themes/NAME.json` | Your themes; View > Theme… (`choose-theme`) picks one | | [Themes](documentation/themes.md) |
| `icon_themes/NAME.json` | Your icon themes, with their SVG files beside them; View > Icon Theme… (`choose-icon-theme`) or `"icon_theme": "NAME"` picks one | | [Icon themes](documentation/icon-themes.md) |
| `tasks.json`, `debug.json` | Tasks and debug configurations for every project | | [Terminal and tasks](documentation/terminal-and-tasks.md), [Debugger](documentation/debugger.md) |
| `extensions/` | Installed extensions | | [Extensions](documentation/extensions.md) |
| `containers/layout.json` | Where you dragged cards of the Containers tab (positions only) | | [Containers](documentation/containers.md) |
| `python.json` | Per project, the Python interpreter you chose in the list (written by Wye) | Run > Python Interpreter… (`python-choose-interpreter`) | [Python](documentation/python.md) |
| `rules/NAME.md` | Your rules for agents, for every project; the default ones go with every message to Wye Agent | Agent > Rules Library… (`agent-rules-library`) | [AI agent](documentation/ai-agent.md) |

A project can add its own `.wye/tasks.json`, `.wye/debug.json` and `.wye/data_sources.json`,
and `.editorconfig` files for indentation and white space (see
[EditorConfig](documentation/editorconfig.md)); there are no per-project settings. Nothing a project defines (its servers, tasks, extensions
with native code, the filters of its git configuration) runs before you trust the folder. Downloaded language servers and models go
to a separate data folder (`$WYE_DATA_DIR`, else `~/.local/share/wye`).

A short `settings.json`:

```jsonc
// ~/.config/wye/settings.json
{
    "font_size": 14,
    "font": "JetBrains Mono",
    "theme": "wye-light",           // or "catppuccin-mocha", "gruvbox-dark", "nord-light"...
    "soft_wrap": true,
    "remove_trailing_whitespace_on_save": true,
    "ensure_final_newline_on_save": true,
    "languages": {
        "c": { "tab_width": 8 },
        "go": { "use_tabs": true, "format_on_save": true },
    },
    "keystrokes": true, // show the keys being pressed, for screencasts
    "zen_mode": { "max_width": 90, "full_screen": true }, // View > Zen Mode, or its button
    "accessibility": { "screen_reader": "auto", "tab_moves_focus": false,   // screen readers
                       "sounds": { "play": "auto", "volume": 50 } },        // and sounds
    "ui_font": "text", // the interface in the text's font; default: the system's
    "tabs": { "font_size": 12, "git_status": true },
    "file_tree": { "auto_fold_dirs": false }, // a row for every folder
    "terminal": { "font": "Iosevka" },
    "wrap_guides": [80],
    "theme_overrides": { "tab_bar": "#1e2127", "pane_divider": "#3e4451" },
}
```

Most of the look can be changed: tabs, the file tree, the status bar and terminals
each take a font and a size of their own (`tabs`, `file_tree`, `status_bar`, `terminal`), and
a theme has a color for each part of the window (tab bar, borders, status bar, popups, gutter,
git, diagnostics, the terminal's ANSI colors) that follows a general color unless it is named.
The gutter, scrolling, scroll bars, the tabs' cross and the terminal's cursor have settings of
their own. So have the buttons of the tab bar (`tab_bar.show_nav_history_buttons`,
`tab_bar.show_tab_bar_buttons`), the meters of the status bar (`status_bar.meters`) and the
marks of problems in the file tree (`file_tree.diagnostics`). `theme` can name a light and a
dark theme that follow the system;
see [documentation/settings.md](documentation/settings.md#parts-of-the-window) and
[documentation/themes.md](documentation/themes.md#derived-colors).

![The list of themes open over a C file: each theme with where it comes from and whether it is dark or light, the window drawn in the one selected](documentation/screenshots/theme-picker.png)

View > Theme… lists every theme and draws the window in the one selected as the selection
moves; Enter writes it to `settings.json`, Escape goes back
(see [documentation/themes.md](documentation/themes.md#choosing-a-theme)).

[documentation/settings.example.jsonc](documentation/settings.example.jsonc) lists every key with its default and
its range. Settings of one feature are on its page: language servers (`lsp`,
`document_highlights`, `code_lens`, `format_on_type`), spell checking (`spell_check`), extensions (`extension_registry`), git
(`inline_blame`, `git`: blame column, commit messages, pull, pull requests), large files (`large_files`: read in the background, plain, read-only), the project scan (`file_scan_exclusions`,
`file_scan_inclusions`), the review (`review`), code coverage (`coverage`), comparing two files (`compare`), collaboration (`collab`), the agent (`ai`,
`mcp_servers`, `agents`), edit predictions (`edit_predictions`), voice input (`voice`), screen recording (`record`), data sources
(`data_sources`), local history (`local_history`), modal editing (`modal_editing`, `modal`), zen mode (`zen_mode`), accessibility (`accessibility`), telemetry (`telemetry`) the check for a newer Wye (`updates`) and the limit of the files it keeps (`storage`); [documentation/settings.md](documentation/settings.md#settings-described-elsewhere)
has the table.

Secrets are never written in the settings. The model key is read from the environment variable
named by `ai.api_key_env` (default `ANTHROPIC_API_KEY`), and a database password from `op://...`,
`$VARIABLE` or `~/.pgpass`. The token for pull requests comes from `GH_TOKEN`, `GITHUB_TOKEN`
or `gh auth token` (sign in with `gh auth login`) for GitHub, `GITLAB_TOKEN` or `glab` for
GitLab, and `BITBUCKET_TOKEN` for Bitbucket, unless `git.hosting` is `"none"`. With the 1Password CLI, put the reference in a `.env.tpl`, for
example `ANTHROPIC_API_KEY=op://Company/Anthropic/api-key`, and start Wye with:

```sh
op run --env-file=.env.tpl -- build/release/wye .
```

## Layout

```
src/base       arenas, strings, arrays, hash maps, UTF-8, grapheme clusters, thread pool,
               regular expressions, fuzzy matching, JSON, SHA-256, PNG, SVG, DEFLATE, ZIP,
               CSV records (csv.c)
src/platform   headless: clock, files, child processes, pty, sockets, file watching, TLS (tls.c)
               window_sdl.c: window, events, timers, clipboard, dialogs
               cocoa.m: the macOS menu bar, the icon in it and Trash (Objective-C)
               accessibility.h: what a screen reader is given; accessibility_cocoa.m on macOS
               (Objective-C), accessibility_atspi.c elsewhere
               record.c, record_avf.m: the system's video encoder (AVFoundation on macOS)
src/telemetry  what the editor measures about itself: metrics kept in memory, an event log,
               hangs and crash reports, who used the processor and the memory
src/text       metric tree, rope, CRDT buffer, operation codec, documents on disk and the
               encodings they are read and written in, line diff,
               patch, three-way merge, multibuffer, search, Markdown parsing, Jupyter
               notebooks as JSON text (notebook.c)
src/language   tree-sitter (registry, syntax trees, highlighting, outline), JSON-RPC, LSP client,
               snippets, language server downloads, code cells (`# %%`), Wye's own Python
               analysis: inspections, refactorings, postfix templates (python_*.c)
src/display    display map: folds, inlays, tabs, soft wrap; the arithmetic of indent guides
               and of the minimap
src/editor     selections, movement, editing commands, find and replace, Vim's and Helix's
               modes (modal.c; the grammars in modal_vim.c, modal_helix.c, the command line
               in modal_ex.c, text objects in modal_text.c)
src/ui         flexbox-style layout
src/workspace  project scan, .gitignore rules, settings, keymap, themes,
               project search, tasks, git, interactive rebase lists, review state,
               what the files of a folder are made of (code_stats.c), which Python a
               project uses and its packages (python_env.c, python_packages.c), Python
               values read as tables (python_data.c), the windows of the process, where a
               path opens and the session's list of windows (windows.c), unsaved texts
               kept for the next start (hot_exit.c), a macro's steps and its file (macro.c),
               coverage reports read, added up and kept on their lines (coverage.c)
src/term       terminal core: escape sequences, cell grid, scrollback, keys
src/a11y       what a window says of itself to a screen reader: the tree of roles, labels and
               states, its comparison with the last one, the queries on a text; for Linux, a
               D-Bus client (dbus.c) and the tree as AT-SPI objects (atspi.c, atspi_bridge.c);
               the sounds of what a line has (sounds.c)
src/debug      DAP client and launch configurations; the adapter that drives gdb (wye-gdb),
               its records (gdbmi.c), chip descriptions (svd.c)
src/device     boards on USB: UF2 firmware files and bootloader drives, the flash
src/collab     sharing over a socket, network, encryption, relay, sessions; wye-relay, wye-host
src/net        HTTP client (plain sockets, Unix sockets, curl for HTTPS), child processes,
               a loopback server for pages the browser opens, OAuth sign-ins (oauth.c),
               the hosting service's API (pull requests, threads, checks), ZMTP and the
               Jupyter kernel protocol (zmtp.c, jupyter.c), what a second `wye` hands to the
               one that runs (instance.c), whether a newer Wye exists (update.c)
src/ai         model providers (Anthropic, Gemini, chat completions), pictures (image_gen.c),
               tools, MCP over stdio and HTTP with MCP Apps, agent loop, ACP, project rules files, following
               an agent through the files (follow.c), every thread's messages searched
               (thread_search.c), the plan written for review (agent_plan.c)
src/browser    what the agent's web tools need: site rules, search services, the Chrome DevTools
               Protocol on a pipe (cdp.c), a page read as a numbered outline (snapshot.c), the
               browser of a thread and its recording (browser.c, capture.c)
src/office     documents and archives made into text for the agent (office*.c, html_text.c),
               workbooks and CSV read as sheets of cells for the table view (sheet.c)
src/predict    edit predictions: history, prompt, engine, models, llama-server
src/voice      voice input: WAV, speech detection, Whisper requests, spoken commands, whisper-server
src/record     screen recording: the clock of frames and sound, frames fitted and the pointer drawn,
               the encoder's thread, ffmpeg fed a Matroska stream
src/ext        WebAssembly interpreter, extension loader
src/db         the protocols of PostgreSQL, MySQL and SQL Server (pg.c, mysql.c, tds.c), the
               sqlite3 program as a session (sqlite.c), connections, catalog, SQL tokenizer and
               its dialects, data source settings, query plans (plan.c), changes turned into
               SQL (edit.c), files read for import (import.c) and written for export (export.c)
src/docker     Docker and Podman: endpoint, Engine API engine, decoders, Compose topology and
               pods, graph layout, the podman program asked for a socket (podman.c)
src/kube       Kubernetes, read only: objects and their decoders, the cluster as lists kept by
               watches, cards and links, `kubectl proxy` and what goes through it
src/pcb        circuit boards: Gerber, Excellon and KiCad readers, a renderer on the processor
src/mesh       3D models: the STL reader, a renderer on the processor
src/gfx        renderer (Metal on macOS, OpenGL elsewhere), fonts, shaping, glyph atlas
src/app        the executable
tests          unit tests (one runner, `wye_tests [filter]`), scripted stand-ins (fake_*.c)
tests/app      application tests (<area>/*.wye), their fixtures, and the scripts of the smoke targets
fuzz           fuzz targets, usable with libFuzzer or the bundled driver
queries        Wye's own tree-sitter queries (folds, indentation, outline)
extensions     the extension API (wye.h) and an example
icons          Wye's own SVG icons, embedded at build time
tools          generators (grammars, Unicode tables), mutation testing (mutate.py), the check
               that src/app keeps no state in globals (check_app_globals.py)
third_party    vendored tree-sitter runtime and grammars, at pinned commits
documentation  the documentation, one page per feature, and settings.example.jsonc
```

Modules only depend on the ones listed before them, and everything except `src/gfx`,
`window_sdl.c` and `src/app` is headless: it is what the tests, the fuzzers, `wye-relay`,
`wye-host` and `wye-gdb` link. [AGENTS.md](AGENTS.md) has the exact graph.

## Decisions

The choices that shape the code.

| Decision | Choice | Why |
| --- | --- | --- |
| Primary platform | macOS, kept portable to Linux | It is the development machine. CI builds and tests the headless modules on Linux too. |
| Windowing library | SDL3 | One dependency for window, input, clipboard and timers. Only `window_sdl.c` includes it. |
| Graphics API | Metal on macOS, OpenGL 3.3 core elsewhere | OpenGL is deprecated on macOS. Each backend is one file behind `src/gfx/gfx.h` (`renderer_metal.m`, `renderer.c`) and both draw the same pixels. `-DWYE_RENDERER=OPENGL` builds the OpenGL one on macOS too. |
| Build system | CMake + Ninja behind a Makefile | One command per task, and `compile_commands.json` for clangd. |
| Text layout | Monospace cell grid | Exact cursor and wrap arithmetic, shared with the terminal. No proportional fonts. |
| Regular expressions | Hand-written engine (`base/regex.c`) | Linear time by construction, no dependency. |
| UI | Immediate mode | Layout, drawing and hit-testing every frame from the application's own state. |
| Settings format | JSON with comments | One hand-written parser serves settings, keymap, themes, sessions and JSON-RPC. |

## Contributing

[AGENTS.md](AGENTS.md) is the guide for anyone changing the code, person or coding agent: the
layout and the dependency rule between modules, the C conventions, how tests are written, and
what to run before a change is done. In short: `make format-check`, `make werror` and
`make test` pass, a bug fixed comes with a test that failed before, and a change a person can
see updates its page in [documentation/](documentation/README.md).

## Sponsoring

Wye is free software, written and maintained in spare time. If it is useful to you, you can
[sponsor its development](https://github.com/sponsors/lucazulian): it goes toward prebuilt
releases, more platforms and faster fixes.

## License

Copyright (C) 2026 Luca Zulian

Wye is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version. It is distributed in the hope that it will be
useful, but without any warranty; without even the implied warranty of merchantability or
fitness for a particular purpose. The full text is in [LICENSE](LICENSE).

The code in `third_party/` is vendored at pinned commits and keeps the license of each project
(MIT, Apache 2.0 or CC0); [third_party/README.md](third_party/README.md) lists them.
