# Wye documentation

Wye is a code editor with real-time collaboration built in. These pages describe what it does
and how to set it up, one feature per page, each ending with its limits. How the code is laid
out and the rules a change follows are in [AGENTS.md](../AGENTS.md).

Every page about a feature that has settings shows them as a complete `settings.json` excerpt,
each key with its default and the values it takes. All the keys together are also in
[settings.example.jsonc](settings.example.jsonc).

## Getting started

| Page | What it covers |
| --- | --- |
| [Building and running](building.md) | Dependencies, `make` targets, presets, the macOS app, Nix, the checks |
| [Command line](command-line.md) | Flags of `wye`, `wye-relay` and `wye-host`, environment variables, scripts |
| [Application tests](testing.md) | `make app-test`, writing a test: header, fixtures, queries, targets, the clock |
| [Background work](background-work.md) | The thread pool, child processes and other threads: who owns them, how results come back, what closing a project does |
| [Property tests and mutation testing](property-and-mutation-tests.md) | `tests/prop.h`, generators and shrinking, `make properties`, `make mutate` |
| [Settings](settings.md) | Where the files are, how they are read, the general settings |
| [Settings editor](settings-editor.md) | The Settings tab: every setting with a control, search, `@modified`, reset, a language's own values |
| [Keymap](keymap.md) | `keymap.json`, key syntax, contexts, every default key |
| [Themes](themes.md) | Choosing a theme from the list with a preview, built-in themes, theme files, overrides, every color name |
| [Interface controls](interface.md) | Buttons, checkboxes, fields, badges and cards: one look and one set of spacings in every panel |
| [Icon themes](icon-themes.md) | File icons, icon theme files, the rules and the SVG they accept |
| [Commands and menus](commands-and-menus.md) | The command palette, the menu bar, context menus, every action |

## Editing

| Page | What it covers |
| --- | --- |
| [Editing](editing.md) | Cursors and selections, editing commands, undo, find and replace in a file, saving, autosave |
| [Modal editing](modal-editing.md) | Vim's or Helix's keys over Wye's own: modes, operators and motions, selections first, registers, macros, the command line, settings |
| [Macros](macros.md) | Keys, menus and typed text recorded and played back, macros saved by name, run from a list or a key, the file they are kept in |
| [Display](display.md) | Soft wrap, folds, inlay hints, panes and tabs, recent tabs (Ctrl+Tab), windows and what they share, docks, the status bar |
| [Accessibility](accessibility.md) | Screen readers (VoiceOver on macOS, Orca on Linux): what the window says of itself, announcements, regions and controls with the keyboard, Read as Text, sounds for what a line has, settings |
| [Menu bar icon](menu-bar-icon.md) | macOS: Wye's icon in the system's menu bar, the count of agent threads that want you, its menu of threads, windows and what opens another |
| [Zen mode](zen-mode.md) | The text alone, in a column in the middle: what it hides, the status bar button, settings |
| [Screen recording](recording.md) | The window or a tab recorded as a video with the microphone: status bar controls, pauses, encoders, settings |
| [Keystrokes overlay](keystrokes.md) | The keys you press shown in bubbles over the window, for screencasts: modes, grouping, settings |
| [Projects and files](projects-and-files.md) | Folders, the file tree, finding files, opening in a new window, the one Wye a second `wye` reaches, sessions, trusting a folder |
| [Hot exit](hot-exit.md) | Quitting without a question: unsaved changes and untitled tabs kept on disk and back at the next start, also after a crash |
| [Local history](local-history.md) | Revisions of every file apart from git, labels, deleted files brought back, undo kept across restarts |
| [Search](search.md) | Search and replace across the project, excerpts, symbols, the outline |
| [Bookmarks](bookmarks.md) | Lines marked to come back to: the mark beside the line, next and previous, the list, kept per project |
| [Color picker](color-picker.md) | A color written in the text changed with a square of saturation and value, hues and opacity, in its own notation |
| [Hex editor](hex-editor.md) | A file's bytes as hexadecimal digits and characters, changed one at a time, saved, undone |
| [Previews](previews.md) | Markdown preview, images, SVG and PDF |
| [Spreadsheets](spreadsheets.md) | Excel and OpenDocument workbooks and CSV files as tables, read-only: sheets, what is shown, the limit of rows |
| [Circuit boards](circuit-boards.md) | Gerber, drill and KiCad files drawn as the board: one layer or the whole board, both sides |
| [3D models](3d-models.md) | STL files, text or binary, drawn as the model: turned with the pointer, zoomed, seen from each side |
| [Encodings](encodings.md) | Files that are not UTF-8 (Latin-1, Windows 1252, UTF-16 and others) read and written as they are; Reopen with Encoding, Save with Encoding, the fallback |
| [EditorConfig](editorconfig.md) | The `.editorconfig` files of a project: indentation, line endings, white space on save, a wrap guide |
| [HTML tags and Emmet](html-tags-and-emmet.md) | Closing tags as they are typed, renaming both tags of an element, Emmet abbreviations |
| [Languages](languages.md) | Built-in languages, per-language settings, grammars of your own |
| [Language servers](language-servers.md) | Completion, diagnostics, navigation, formatting; servers and their settings |
| [Snippets](snippets.md) | Your own snippets in the `.code-snippets` format: files, prefixes, tab stops, several cursors |
| [Python refactoring](refactoring.md) | Extract Method, Change Signature and Move for Python; inspections and their fixes; live and postfix templates |
| [Spell checking](spell-checking.md) | Misspelled words in comments, strings and text; suggestions; dictionaries |

## Tools

| Page | What it covers |
| --- | --- |
| [Terminal and tasks](terminal-and-tasks.md) | The terminal dock, `tasks.json`, the ▶ run buttons in the gutter, test results |
| [Code coverage](coverage.md) | Coverage reports (LCOV, Cobertura, Go) shown beside the lines, in the tree, the status bar, a summary tab and the review; Run with Coverage |
| [Git](git.md) | Change marks, staging, the git panel, commits, branches, blame |
| [Review](review.md) | Reviewing a change against any base: cards, comments, the guide |
| [Review with the agent](review-agent.md) | The agent explains a change, proposes review comments you accept, discuss or dismiss |
| [Pull requests](hosting.md) | GitHub pull requests in the review, through `gh`: discussion, changes and commits, viewed files, threads, submitting a review, checks and their logs |
| [Compare](compare.md) | Two files, or a file and its saved version, the clipboard or a revision, as a diff: unified or split |
| [Debugger](debugger.md) | Debug adapters, `debug.json`, breakpoints, stepping, variables |
| [Python](python.md) | The project's interpreter, environments and packages, code cells (`# %%`) run in a console |
| [Notebooks](notebooks.md) | Jupyter notebooks shown as cells, run in a Python kernel, and values viewed as tables |
| [Boards and microcontrollers](embedded.md) | The serial monitor, flashing a UF2 file over USB, debugging through gdb and a probe, registers and peripherals; an example for the Raspberry Pi Pico |
| [Data sources](data-sources.md) | PostgreSQL connections, tables and changing their cells, the SQL console, query plans |
| [HTTP client](http-client.md) | Request files (`.http`, `.rest`): sending requests, variables, environments, the answer |
| [Project statistics](project-statistics.md) | Files, languages, lines of code, comments and blank lines, folders and the longest files of the project or a folder |
| [Containers](containers.md) | Docker containers as a graph by Compose project: state, links, stats, logs, actions |
| [Podman](podman.md) | Podman's containers as a graph by pod and Compose project, in a tab of its own: the socket or the podman program |
| [Kubernetes](kubernetes.md) | A cluster as a graph by namespace, read only, through kubectl: health, links, pods, events, logs |
| [Telemetry](telemetry.md) | Local metrics, the event log, crash and hang reports, the telemetry panel |
| [Updates](updates.md) | Being told of a newer release, or of new commits: the check, the status bar's item, the card |
| [Clean up files](clean-up.md) | How much the files Wye keeps for itself take, the warning over a limit, and their removal |

## Working with others and with models

| Page | What it covers |
| --- | --- |
| [Collaboration](collaboration.md) | Sharing a file or a project, the relay, guests |
| [Remote development](remote-development.md) | A folder over ssh or in a container, edited from this window |
| [AI agent](ai-agent.md) | Model settings, the agent panel, @-mentions and slash commands, the rules library, profiles, checkpoints, long threads compacted, MCP servers, external agents |
| [Inline assistant](inline-assistant.md) | A selection rewritten as you describe it, a terminal command written from a description |
| [Agent threads](agent-threads.md) | Threads kept and watched, worktrees, commands and permission modes, `wye ctl` |
| [The agent on the web](agent-browser.md) | Pages fetched and searched by the agent, a browser it drives and you watch, site rules, recordings, `wye ctl browser` and `wye ctl mcp` |
| [Edit predictions](edit-predictions.md) | Next-edit suggestions from a local model |
| [Voice input](voice-input.md) | Dictation and spoken commands, through Whisper on your machine |
| [Extensions](extensions.md) | Languages, themes and commands brought by WebAssembly extensions |

## Keeping this folder right

Each change to Wye that a person can see updates the page of its feature in the same change.
That covers an action, a key, a menu entry, a setting, a file Wye reads, a flag or a limit. A
new feature gets a new page and a row above. The code is the reference when the two disagree;
[AGENTS.md](../AGENTS.md) says how to check.
