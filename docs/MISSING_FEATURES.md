# Missing features, compared with Zed and PyCharm

What Wye does not do that Zed or PyCharm do, with a priority for each. It was written by
reading Wye's sources, its list of actions (`k_actions` in `src/app/workspace.c`) and the
"Limits" section of every phase document. Zed and PyCharm are described as they work in
their current releases. An entry marked **Implemented** has been done since, and says where;
the phase documents describe what Wye does.

## How to read it

| Priority | Meaning |
| --- | --- |
| **P0** | Expected by anybody who edits code every day. Their absence is felt within an hour. Mostly small. |
| **P1** | What makes an editor usable for real projects: tests, environments, git and debugging in depth. |
| **P2** | Valued by many, missed by some. Worth doing once P0 and P1 are done. |
| **P3** | Large, or far from what Wye is for. Listed so the choice not to do them is explicit. |

Effort is a rough size for one person who knows the code: **S** a day or two, **M** a week,
**L** several weeks, **XL** a project of its own.

Every entry has to respect the ground rules in [PROMPT.md](PROMPT.md): every command is a
named action and is in the menus; positions that outlive an edit are anchors; input from
outside is hostile; no new libraries beyond the allowed ones.

## Summary

| # | Feature | Priority | Effort | Zed | PyCharm |
| --- | --- | --- | --- | --- | --- |
| 1 | Toggle comment (**implemented**) | P0 | S | yes | yes |
| 2 | Line commands: move, duplicate, delete, join, insert above/below (**implemented**) | P0 | S | yes | yes |
| 3 | Select all occurrences, column selection (**implemented**) | P0 | S | yes | yes |
| 4 | Case, sort and whitespace transforms (**implemented**) | P0 | S | yes | yes |
| 5 | Tabs: reorder, drag between panes, pin (**implemented**) | P0 | M | yes | yes |
| 6 | File tree: move, copy, duplicate, drag and drop (**implemented**) | P0 | M | yes | yes |
| 7 | Breadcrumbs and sticky scroll (**implemented**) | P0 | M | yes | yes |
| 8 | Outline panel (**implemented**) | P0 | M | yes | yes |
| 9 | Terminal: search, reflow on resize | P0 | M | yes | yes |
| 10 | Test runner and run buttons in the gutter | P1 | L | yes | yes |
| 11 | Python environments | P1 | M | partly | yes |
| 12 | Git in depth: conflicts, amend, stash, log graph | P1 | L | partly | yes |
| 13 | Debugger in depth: conditions, logpoints, values in the text | P1 | M | yes | yes |
| 14 | Language servers in depth | P1 | L | yes | n/a |
| 15 | Several language servers per file, and for added folders | P1 | M | yes | n/a |
| 16 | Agent: commands, project rules, kept threads | P1 | M | yes | yes |
| 17 | Large files opened in the background | P1 | M | yes | yes |
| 18 | TSX, SCSS, Less, HTML | P1 | S | yes | yes |
| 19 | User snippets | P1 | S | yes | yes |
| 20 | Local history and undo kept across restarts | P2 | M | no | yes |
| 21 | Settings and keymap editors | P2 | L | yes | yes |
| 22 | Vim mode | P2 | XL | yes | plugin |
| 23 | Edit predictions (**implemented**) | P2 | L | yes | yes |
| 24 | Refactorings beyond rename | P2 | L | via servers | yes |
| 25 | TODO list of the project | P2 | S | no | yes |
| 26 | Spell checking | P2 | M | no | yes |
| 27 | Minimap | P2 | M | yes | plugin |
| 28 | Several projects in one window or process | P2 | L | yes | yes |
| 29 | Database tools | P2 | XL | no | yes (Pro) |
| 30 | Remote development (SSH, containers) | P3 | XL | yes | yes |
| 31 | Notebooks and a REPL | P3 | XL | partly | yes |
| 32 | HTTP client | P3 | M | no | yes |
| 33 | Profiler and coverage | P3 | L | no | yes |
| 34 | Inspections of its own | P3 | XL | no | yes |
| 35 | Extension registry | P3 | L | yes | yes |
| 36 | Calls and screen sharing | P3 | XL | yes | partly |
| 37 | Platforms: Windows, Metal, auto-update | P3 | XL | yes | yes |
| 38 | Accessibility and right-to-left text | P3 | L | partly | yes |

## P0: everyday editing

### 1. Toggle comment: Implemented

Cmd+/ and Alt+Cmd+/ (Edit menu, editor's context menu): `editor_toggle_line_comment` and
`editor_toggle_block_comment` in `src/editor/editor.c`. The markers of the built-in languages
are in `k_comments` (`src/language/language.c`), and `language.json` and extensions give
`"line_comment"` and `"block_comment"`. The language at the cursor is found through the
injected layers (`syntax_language_at`), so a code block in Markdown uses its own language.
Tests: `editor_toggle_line_comment`, `editor_toggle_block_comment`,
`language_comment_markers`. Described in [phase 3](phase-3-editor-view.md#default-keys).
One difference from Zed: a single decision covers all the cursors, where Zed decides for each
selection. What follows is the analysis as it was written before.

**Others.** Cmd+/ comments or uncomments the selected lines with the language's line comment
(`//`, `#`, `--`). Cmd+Alt+/ (PyCharm: Cmd+Alt+/) wraps the selection in a block comment.
With several cursors each line is handled once. Indentation is kept: the marker goes at the
smallest indentation of the block, as Zed does.

**Wye.** Nothing: there is no action, and languages do not know their comment markers.

**What is needed.** A `line_comment` and `block_comment` pair per language in `k_builtin`
(`src/language/language.c`), and the same keys for extensions' languages. An
`editor_toggle_comment` in `src/editor` that works on the selection's lines as one undoable
edit, with tests for mixed commented and uncommented lines, blank lines, several cursors and
embedded languages (the marker of the language at the cursor, from the injection).

### 2. Line commands: Implemented

Edit > Lines, and keys: Ctrl+Cmd+Up/Down move, Alt+Shift+Down/Up duplicate, Cmd+Shift+K
delete, Ctrl+J join, Cmd+Enter and Cmd+Shift+Enter insert below and above. In
`src/editor/editor.c`: `editor_move_lines`, `editor_duplicate_lines`, `editor_delete_lines`,
`editor_join_lines`, `editor_insert_line`. All work with several cursors: lines next to each
other move as one block. Tests: `editor_move_lines`, `editor_duplicate_and_delete_lines`,
`editor_join_and_insert_lines`, `editor_line_commands_keep_folds`. A closed fold counts as one
line: a line moves past it, and moving, duplicating or deleting it acts on the whole fold, which
stays closed (`dmap_fold_range`, `dmap_folds_in`, `dmap_unfold_range` in the display map, test
`display_fold_ranges`). Described in [phase 3](phase-3-editor-view.md#default-keys).
Differences from the analysis below:
- Moving is on Ctrl+Cmd+Up/Down, because Alt+Up/Down were already Expand and Shrink
  Selection.
- Folds are not part of undo: undoing a move brings the text back, and the moved fold opens.

What follows is the analysis as it was written before.

**Others.** Move the line or the selected lines up and down (Alt+Up/Down in Zed,
Alt+Shift+Up/Down in PyCharm). Duplicate a line or the selection (Cmd+Shift+D, or
Alt+Shift+Down). Delete the line (Cmd+Shift+K, PyCharm Cmd+Backspace). Join lines (Ctrl+J).
Insert a line above or below without breaking the current one (Cmd+Shift+Enter, Cmd+Enter).

**Wye.** None of these. Moving a line takes cut, a movement and paste.

**What is needed.** Editor commands in `src/editor`, each one edit for undo, working with
several cursors (lines touched by two cursors moved once). Moving lines must keep folds and
the selection on the moved text. Default keys follow Zed's.

### 3. Select all occurrences, column selection: Implemented

Cmd+Shift+L selects every occurrence (a whole word when started from a cursor), Alt+Enter in
the find bar selects every match, with the bar's options. Column selection with
Alt+Shift+Cmd+arrows or Alt+drag; Alt+click adds a cursor. Selection menu, and Select All
Occurrences in the editor's context menu. In `src/editor/editor.c`:
`editor_select_all_occurrences`, `editor_find_select_all`, `editor_select_columns`,
`editor_extend_columns`. Tests: `editor_select_all_occurrences`, `editor_column_selection`; the
editor fuzz target drives all four. Described in
[phase 3](phase-3-editor-view.md#default-keys). Differences from the analysis below:
- The column keys are Alt+Shift+Cmd+arrows, as in VS Code, since Alt+Shift+Up/Down duplicate
  lines (item 2).
- Selections stop at 10,000, not at Find's 200,000 matches: each one is drawn and edited.
- No virtual space: past the end of a short row, a selection is left out, or a cursor goes at
  the row's end when the rectangle has no width. The goal column is kept, so moving on
  returns to it.

What follows is the analysis as it was written before.

**Others.** Cmd+Shift+L (Zed) or Ctrl+Cmd+G (PyCharm) puts a cursor on every occurrence of
the selection. Alt+drag or Alt+Shift+arrows make a rectangular selection; Zed and PyCharm
also add a cursor with Alt+click. Wye already has select-next-occurrence and cursors above
and below; the click handler passes Alt to the view.

**Wye.** No "all occurrences", no rectangular selection by drag or keys.

**What is needed.** `editor_select_all_occurrences` (case and whole-word options as Find
has them, capped like Find at its match limit). Column selection as a set of selections,
one per line, clipped to each line's length, with virtual columns past the end of short
lines.

### 4. Case, sort and whitespace transforms: Implemented

Edit > Transform: UPPERCASE, lowercase, Title Case, snake_case, camelCase, kebab-case (the
first two also in the editor's context menu). Edit > Lines: Sort Lines, Sort Lines Ignoring
Case, Reverse Lines, Remove Duplicate Lines, Trim Trailing Whitespace. Settings
`remove_trailing_whitespace_on_save` and `ensure_final_newline_on_save`, applied before
formatting, keeping Markdown's two-space line breaks. Pure string functions in
`src/editor/transform.c` (`text_change_case`, `text_order_lines`), applied by
`editor_change_case`, `editor_order_lines`, `editor_trim_trailing_whitespace` and
`editor_ensure_final_newline`; `unicode_to_upper` and `unicode_to_lower` in
`src/base/utf8.c`. Tests: `transform_change_case`, `transform_order_lines`,
`utf8_case_mapping`, `editor_change_case_and_order_lines`,
`editor_trim_whitespace_and_final_newline`, `config_settings_whitespace_on_save`; the editor
fuzz target drives them. Described in [phase 3](phase-3-editor-view.md#default-keys).
Differences from the analysis below:
- Case mapping is one code point to one code point, for ASCII, Latin-1, Latin Extended-A,
  Greek and Cyrillic; no special casing ("ß" stays "ß").
- The two settings are general only, not per language; both are off by default.

What follows is the analysis as it was written before.

**Others.** Upper, lower, title, snake, camel and kebab case on the selection. Sort lines,
reverse lines, remove duplicate lines. Trim trailing whitespace and make sure of a final
newline on save, as settings (`remove_trailing_whitespace_on_save` and
`ensure_final_newline_on_save` in Zed).

**Wye.** None of these, and no such settings.

**What is needed.** Text transforms as actions over the selections (on the word at the cursor
when nothing is selected), in the Edit menu. Two settings, applied before formatting on save
and skipped for Markdown's two-space line breaks unless asked. Tests for each, with
graphemes and several cursors.

### 5. Tabs: reorder, drag between panes, pin: Implemented

A tab is dragged by its title: to another place in its tab bar, to another pane's tab bar or
middle, or to the outer quarter of a pane, which splits it there. An accent line or a tinted
half shows where it would land. Actions `move-tab-left`, `move-tab-right` (Ctrl+Shift+PageUp
and PageDown), `move-tab-to-next-pane` and `pin-tab`, in View > Editor Layout and in the
tab's context menu. A pinned tab stays at the left, shows a pin instead of the cross (a click
on it unpins), is skipped by Close Others, Close to the Right and Close All, and is saved
with the session. Code: `app_move_tab`, `app_split_with_tab`, `act_tab_move`, `act_pin` in
`src/app/workspace.c`; `tab_drop_at`, `tab_drag_move`, `tab_drag_drop`, `tab_drag_draw` in
`src/app/panels.c`. Checked by `make smoke` (the actions, under ASan) and by scripted drags
whose screenshots were inspected; there is no unit test, as the pane tree lives in `src/app`.
Described in [phase 4](phase-4-ui-workspace.md#panes-tabs-documents).
Differences from the analysis below:
- No limit on the number of open tabs.
- Tabs do not move between the terminal dock and the editor panes, nor between windows.
- Cmd+W still closes a pinned tab; only the commands that close several skip it.

What follows is the analysis as it was written before.

**Others.** Tabs are dragged to a new place, or to another pane, or to the edge of a pane to
split it. Tabs can be pinned (kept to the left, not closed by "close others"). PyCharm can
also limit the number of open tabs.

**Wye.** Tabs cannot be reordered or moved (phase 4, Limits). Splitting gives a second view
of the same file.

**What is needed.** Dragging in `src/app/panels.c`, with a drop indicator; a drop on a pane's
edge splits it. Actions for keyboard users: move tab left or right, move to next pane. Pins
are a flag on the tab, saved with the session.

### 6. File tree: move, copy, duplicate, drag and drop: Implemented

In the file tree: drag a file or folder onto a folder (or onto a file, for the folder it is
in, or below the last row for the project's folder) to move it, with Alt to copy. Cut, Copy,
Paste and Duplicate in the context menu (Cmd+X, Cmd+C, Cmd+V, Cmd+D in the tree). A file or
folder dropped from the system's file manager on the tree is copied into the folder under
the pointer. Nothing is ever written over: a move onto a taken name is refused, a copy takes
the name "name copy.ext", then "name copy 2.ext". Tabs of a moved file, or of files below a
moved folder, follow it. Code: `os_copy_path` and `os_copy_name` in `src/platform/os.c`;
`files_transfer` and `tree_clip` in `src/app/files.c`; `tree_drop_row`, `tree_drop_folder`
and `tree_release` in `src/app/workspace.c`. Tests: `os_copy_path_file_and_folder`,
`os_copy_name_is_free`; `make smoke` duplicates, copies and pastes a file; scripted drags
(move, and copy with Alt) were checked on disk. Described in
[phase 4](phase-4-ui-workspace.md#files-and-folders).
Differences from the analysis below:
- Language servers are not told (`willRenameFiles`, `didRenameFiles`: item 14), and git is
  not told either: it sees a deletion and a new file until both are staged.
- One entry at a time: the tree has a single selection.
- A move is a `rename`, so it fails between two file systems; a copy does not.
- No undo of a move or a copy.
- The drop from the file manager has not been run by a script (scripts cannot drop files) nor
  tried by hand.

What follows is the analysis as it was written before.

**Others.** Drag files and folders within the tree to move them, with Alt to copy. Cut, copy,
paste and duplicate in the context menu. Drag from Finder into the tree to copy in. PyCharm
moves Python modules and updates imports (see 24).

**Wye.** New, rename and Trash only (phase 4, Limits). Dropping a folder on the window opens
it as the project.

**What is needed.** Copy and move in `src/app/files.c`, refusing to overwrite without asking,
and open tabs following a moved file (their path changes, their buffer stays). Language
servers told through `workspace/willRenameFiles` and `didRenameFiles` (see 14), and git
seeing a move rather than a deletion. Undo of a move is a nice extra, not a requirement.

### 7. Breadcrumbs and sticky scroll: Implemented

Under the tab bar, a line shows the file's path and the outline items around the cursor
("src/shapes.py › Shape › area"). A click on the path selects the file in the file tree; a
click on a symbol takes the cursor to it. While the text scrolls, the first lines of the
scopes around the top line stay at the top of the view, up to five, colored as in the text;
a click on one goes to it. Settings `breadcrumbs` and `sticky_scroll`, both on by default.
Code: `outline_enclosing` in `src/language/syntax.c` (and `OutlineItem.end`); the cached
outline and `crumbs_draw`, `crumbs_click` in `src/app/outline.c`; `sticky_items` and
`draw_sticky` in `src/app/editor_view.c`. Tests: `syntax_outline_enclosing`,
`config_settings_breadcrumbs_sticky`; screenshots of a Python file were inspected.
Described in [phase 5](phase-5-syntax.md#using-it).
Differences from the analysis below:
- A breadcrumb jumps to its symbol; it does not list the siblings.
- Neither is shown in a multibuffer, a preview or the terminal.
- No action or menu item turns them on and off: the settings do.

What follows is the analysis as it was written before.

**Others.** A line above the text shows where the cursor is: the file's path, then the class
and function around it, each clickable to jump or list siblings (Zed's breadcrumbs, PyCharm's
breadcrumbs). Sticky scroll keeps the headers of the enclosing scopes at the top of the view
while their bodies scroll (Zed's sticky scroll, PyCharm's "sticky lines").

**Wye.** The outline query exists for every built-in language (`outline.scm`, used by
go-to-symbol), but nothing shows the scope of the cursor.

**What is needed.** From the outline, the chain of items containing the cursor, recomputed
when the syntax tree changes. Breadcrumbs drawn in the tab's header; sticky lines drawn over
the top of the text, as many as the nesting with a cap of five, a click jumping to the
header. Settings to turn each on and off.

### 8. Outline panel: Implemented

A side panel (View > Outline Panel, Cmd+Shift+B, `"outline"` in `panels`) lists the symbols
of the file in the active tab, indented by nesting, with their line numbers. The selection
follows the cursor; typing filters by fuzzy match; Up, Down and Enter, or a click, take the
cursor to a symbol (a double click also gives the focus back to the text). Code:
`src/app/outline.c` (`outline_of`, `outline_panel_draw`, `outline_panel_click`,
`act_outline`), `SIDE_OUTLINE` and `PANEL_OUTLINE`. Checked by `make smoke` (open, filter,
Enter) and by screenshots; the outline itself by the `syntax_outline` tests.
Described in [phase 5](phase-5-syntax.md#using-it).
Differences from the analysis below:
- Fed by the tree-sitter outline query only, not by the server's `documentSymbol`.
- No sorting by kind and no inherited members.

What follows is the analysis as it was written before.

**Others.** A panel with the symbols of the file as a tree, following the cursor and
filtering as you type (Zed's outline panel, PyCharm's Structure tool window, which also
shows inherited members and can sort by kind).

**Wye.** go-to-symbol is a picker: it is gone once a symbol is chosen.

**What is needed.** A side panel (a new `SIDE_` panel, like the git panel), fed by the
outline query, or by the language server's `documentSymbol` when it gives more. Selection
follows the cursor; a click moves the cursor.

### 9. Terminal: search and reflow

**Others.** Cmd+F searches the terminal's scrollback; lines reflow when the width changes; a
file path or a URL in the output is a link (Zed and PyCharm both have all three).

**Wye.** No search in the scrollback, lines not laid out again on resize (phase 8, Limits).
Links are followed.

**What is needed.** Search over the cell grid and scrollback in `src/term`, highlighting
matches and moving the view. Reflow needs the grid to remember which line breaks were soft
(wrapped) rather than real; `src/term` is headless, so both come with tests.

## P1: real projects

### 10. Test runner and run buttons in the gutter

**Others.** A green arrow next to each test function and class runs or debugs it. Results
appear in a tree with pass, fail and the output of each test; failures link to the line, and
the last run can be repeated or only its failures run again (PyCharm's test runner for pytest
and unittest; Zed's "runnables", found by a tree-sitter query per language and run as tasks).

**Wye.** Tasks exist (`.wye/tasks.json`, spawn-task, run-last-task), and the debugger can
launch a program, but nothing knows what a test is.

**What is needed.** A `runnables.scm` query per language that captures tests and `main`
functions, with the command to run each one (`pytest path::name`, `cargo test name`,
`go test -run`). Gutter buttons, run and debug through the existing tasks and debugger. A
results panel parsing JUnit XML, which pytest, cargo-nextest and go-junit-report all write;
that parser is untrusted input with a fuzz target.

### 11. Python environments

**Others.** PyCharm finds `.venv`, Poetry, uv, Conda and pyenv interpreters, lets you choose
one per project and uses it everywhere: the language server, the run configurations, the
debugger, the terminal (activated), the package list. Zed detects a virtual environment for
its Python server and terminal ("toolchains").

**Wye.** Nothing. pyright or the configured server finds what it finds by itself; the
terminal is a plain shell.

**What is needed.** Detection of the environment in the project (`.venv`, `venv`,
`pyproject.toml` with uv or Poetry, `.python-version`), a choice in the status bar, and the
interpreter passed on: to the language server (`python.pythonPath` in its configuration),
to `debugpy`, and as `VIRTUAL_ENV` and `PATH` to terminals and tasks. The same mechanism
fits Node versions and Rust toolchains later. Running a project's interpreter is running
project code: only after `config_is_trusted`.

### 12. Git in depth

**Others.** A three-way merge editor for conflicts (PyCharm), or conflict regions with
"use ours / theirs / both" buttons (Zed). Amend the last commit, stash and unstash, the log
with its graph of branches, compare branches, cherry-pick, interactive rebase (PyCharm).
Blame in the gutter for the whole file. Staging single lines, not only hunks.

**Wye.** Staging by file and hunk, commit, branches, push, fast-forward pull, file history,
inline blame of the cursor's line. Conflicts are marked but not solved; no amend, stash or
graph (phase 9, Limits).

**What is needed, in order.**
1. Conflict regions: parse the markers, show them as blocks with ours, theirs and both
   buttons, each choice one edit.
2. Amend and stash, as `git` commands like the existing ones.
3. A log view with the graph, drawn from `git log --format` output (untrusted, fuzzed).
4. Line staging, by building a patch for the selected lines (`src/text/patch.c` exists).
5. A three-way merge editor reusing the multibuffer.

### 13. Debugger in depth

**Others.** Conditional breakpoints, hit counts and logpoints (print and go on). Exception
breakpoints by kind. Values shown in the text next to each line while stopped (Zed's inline
values, PyCharm's inline debugger), and on hover. Setting a variable from the panel. Several
sessions at once; disassembly for frames without source.

**Wye.** Line breakpoints, stepping, stack, variables, watches, console. The list of what is
missing is in phase 10's Limits.

**What is needed.** Conditions, hit counts and logpoints are fields of a breakpoint sent in
`setBreakpoints`, edited from the gutter's context menu. Inline values from the variables of
the top frame matched to names in the visible lines, using the syntax tree. `setVariable`
from the panel. Hover through `evaluate` with the `hover` context.

### 14. Language servers in depth

**Others.** Zed uses most of the protocol. Missing in Wye, by order of use:
- `documentHighlight`: other uses of the symbol under the cursor highlighted.
- `didChangeWatchedFiles`: servers told when files change on disk; without it, pyright and
  rust-analyzer miss files changed by git or by another program.
- `willRenameFiles` and `didRenameFiles`: imports updated when a file moves (see 6).
- `codeLens`: "3 references", "Run test" above definitions.
- `callHierarchy` and `typeHierarchy`: who calls this, and the subclasses.
- `rangeFormatting` and `onTypeFormatting`: format the selection, or as you type.
- `foldingRange` and `selectionRange`: folds and expand-selection from the server where the
  grammar has none.
- `documentLink`, `prepareRename`, completion `resolve` for documentation fetched late.

**Wye.** The methods used today are listed in `src/language/lsp.c`. Phase 6's Limits says
that changes which create, rename or delete files are refused.

**What is needed.** Each is a request and a way to show it. The JSON parsing of each answer
goes through the existing decoder (fuzzed). File operations in `workspace/applyEdit` need
the same confirmation as an agent's file changes.

### 15. Several language servers per file, and for added folders

**Others.** Zed runs several servers for one language (pyright for types and ruff for lint
and format; typescript-language-server with eslint and tailwind), merging diagnostics and
completions. Folders added to a project are workspace folders of the same server.

**Wye.** One server per language, one project folder per server (phase 6, Limits). Folders
added with "Add Folder to Project" are not seen by servers.

**What is needed.** A list of servers per language in the settings, each with the features
it is used for (format with one, diagnostics from all). Workspace folders for added folders
through `workspace/didChangeWorkspaceFolders`; a server that does not support them gets an
instance of its own.

### 16. Agent: commands, project rules, kept threads

**Others.** Zed's agent and PyCharm's AI Assistant (and Junie) can run terminal commands with
the person's approval, delete and rename files, and read project rules (`AGENTS.md`,
`CLAUDE.md`, `.rules`). Threads are kept and can be reopened. A long thread is summarised
when the context fills up.

**Wye.** The agent reads, searches and proposes edits, which are reviewed. It cannot run
anything, delete or rename; the conversation is not kept and cannot be copied (phase 12,
Limits). [AGENTIC_PROMPT.md](AGENTIC_PROMPT.md) plans a wider workspace.

**What is needed.**
1. Project rules: read `AGENTS.md` (and the usual alternatives) at the root into the system
   prompt.
2. A command tool that runs in a visible terminal tab after approval, with an allowlist
   setting, only in trusted folders.
3. File deletion and rename as reviewed changes.
4. Threads saved under the configuration folder, with a list to reopen them.
5. Copying a message or the whole thread.

### 17. Large files opened in the background

**Others.** Opening a file of hundreds of megabytes shows it at once and loads in the
background; very large files open read-only (PyCharm) or without syntax.

**Wye.** Files load on the main thread: a very large file freezes the window while it opens
(phase 4, Limits).

**What is needed.** Reading and building the rope on the thread pool, the tab showing
progress meanwhile, edits allowed once loaded. A size above which syntax, semantic colors
and servers are off (some limits exist already: 400 KB for semantic colors, 16 MB for
servers).

### 18. TSX, SCSS, Less, HTML

**Others.** All four are built in to both.

**Wye.** `.tsx` opens as plain text, SCSS and Less are not included, and HTML is not built in.
So injections of HTML (in Markdown, in templates) stay uncolored (phase 5, Limits).

**What is needed.** The grammars through `tools/fetch_grammars.py`, following the recipe in
[AGENTS.md](../AGENTS.md). TSX costs 9 MB of generated C; it could instead be an extension
(phase 13) shipped with Wye.

### 19. User snippets

**Others.** Snippets per language in a JSON file (Zed: `snippets/<language>.json`, in the
format VS Code uses). PyCharm calls them live templates and adds variables computed from the
context.

**Wye.** Snippets come only from language servers' completions; the snippet engine exists
(`src/language/snippet.c`).

**What is needed.** Reading `<config>/snippets/*.json` in VS Code's format, offering them in
completion by their prefix, expanding with the existing engine. Also tab stops with several
cursors, which phase 6's Limits says do not work.

## P2: valued by many

### 20. Local history and undo across restarts

**PyCharm** keeps a history of every file, independent of git, with labels at events (a test
run, a refactoring), and can bring back a deleted file. **Zed** has neither. **Wye** keeps
undo for the session only. Since every edit is already an `Operation`, keeping the operations
of a file on disk would give both undo after a restart and a history to browse. The cost is
disk space, capped by age and size.

### 21. Settings and keymap editors

**Zed** has a settings editor with search, beside the JSON file, and a keymap editor that
records a key. **PyCharm**'s settings are all forms. **Wye** has the JSON files only. The
key list in [settings.example.jsonc](settings.example.jsonc) could describe each setting
(type, range, default) in one table that both the parser and an editor read. The editor
would write the JSON file and keep the person's comments.

### 22. Vim mode

**Zed** has a vim mode built in (motions, text objects, registers, visual modes, `:`
commands); **PyCharm** has IdeaVim. **Wye** has none. It is a large piece of work, but every
command is a named action, so most motions map onto existing editor commands. Text objects
can use the syntax tree.

### 23. Edit predictions: Implemented

A local model (`zeta-2.1` or `sweep-1.5b` behind `llama-server`, downloaded and started by
Wye) is asked for the next edit while you type. An insertion within a line is ghost text, any
other change a box beside the lines; Tab accepts as one undo step, Escape dismisses; the status
bar shows the model's numbers. Off by default: `"edit_predictions": { "enabled": true }`. Code:
`src/predict` (history, prompt, engine, models, server) and `src/app/predict.c`. Checked by the
`predict_` tests and `make smoke-predict`, both with a scripted model. Described in
[phase 12a](phase-12a-edit-predictions.md).
Differences from the analysis below and from the design note:
- Not run against a real model or a real `llama-server` where it was built: `make predict` does
  that, and the speed and the quality of the answers are unmeasured.
- The HTTP client is the existing `src/ai/http`; downloads were not unified with
  `language/install.c`.
- Added lines are shown in the box, not as ghost lines.

**Zed** predicts the next edit anywhere in the file (Zeta); **PyCharm** has full-line and
multi-line completion. **Wye** has one-line inline completions. A design exists in
[EDIT_PREDICTIONS.md](EDIT_PREDICTIONS.md).

### 24. Refactorings beyond rename

**PyCharm**'s main strength: extract method, variable, constant and parameter; inline; change
signature; move a class or a function to another module with imports updated; safe delete.
**Zed** relies on the servers' code actions, which for Python (pyright) offer few. **Wye**
has rename and code actions. Writing refactorings of its own, per language, is out of reach
for Wye. What can be done:
- make code actions easy to reach (a light bulb in the gutter, Alt+Enter as in PyCharm);
- support the servers' file operations (14) so moves update imports;
- choose servers that offer more: basedpyright, rope through pylsp, rust-analyzer.

### 25. TODO list of the project

**PyCharm**'s TODO window lists every `TODO` and `FIXME` comment of the project, with
patterns you can configure. Comments are known from the syntax tree, and project search
already walks the files. This would be a multibuffer of the matching comment lines.

### 26. Spell checking

**PyCharm** checks spelling in comments, strings and names (split at camel case), with a
project dictionary. **Zed** has none built in. The `@spell` capture of tree-sitter queries
already marks where checking belongs. The words list would be a file (Hunspell dictionaries
are plain text); suggestions by edit distance. No library needed.

### 27. Minimap

**Zed** has a minimap (off by default); **PyCharm** has it as a plugin. It is a drawing job
in `src/app`: the text drawn at one or two pixels per line with syntax colors, the visible
part outlined, dragging to scroll. Cheaper versions show only change marks and diagnostics
along the scrollbar, which PyCharm also does.

### 28. Several projects in one window or process

**Zed** opens each project in a window of the same process, with a "recent projects" switcher.
Its workspaces can hold several folders, each a full project for servers and git. **PyCharm**
can attach a project to another. **Wye** runs one process per window (New Window starts
another) and its added folders are limited (phase 4, Limits). Both would need the `App` to
hold several workspaces, which is a large change across `src/app`.

### 29. Database tools

**PyCharm Professional** (and DataGrip) connect to databases, browse schemas, edit tables and
complete SQL against the real schema. **Zed** has none. For Wye this is planned in
[DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md) (PostgreSQL first, with OpenSSL for TLS).

## P3: large, or outside Wye's purpose

### 30. Remote development

**Zed** runs a headless server on a remote machine over SSH and edits there with local
latency. **PyCharm** uses remote interpreters (SSH, Docker, WSL), dev containers and
JetBrains Gateway. **Wye** has `wye-host`, which shares a folder over the relay for
collaboration. That is a start for a remote mode, but servers, terminals, tasks and git
would all have to run on the host.

### 31. Notebooks and a REPL

**PyCharm** edits Jupyter notebooks and has a Python console; **Zed** runs cells of a file in
a Jupyter kernel (its REPL). This needs the Jupyter messaging protocol (ZeroMQ, which would be
a dependency or a hand-written implementation) and rich output. Large for Wye.

### 32. HTTP client

**PyCharm**'s `.http` files send requests and show the answers. Wye has an HTTP client of its
own (`src/ai`) and plans TLS. A request file format, a run button and an answer view are
moderate work, but it is a niche next to `curl` in the terminal.

### 33. Profiler and coverage

**PyCharm** profiles (cProfile, yappi) with call trees and flame graphs, and shows test
coverage in the gutter. Coverage is the more useful half: reading `coverage.py`'s JSON or
LCOV and coloring the gutter is moderate once the test runner (10) exists.

### 34. Inspections of its own

**PyCharm**'s hundreds of inspections and quick fixes come from its own analysis of the code.
Wye will not reproduce that; it relies on servers and linters through them (ruff, mypy via
servers, clang-tidy via clangd).

### 35. Extension registry

**Zed** has a registry of extensions installable from inside the editor, with versions and
updates. **PyCharm** has the JetBrains Marketplace. **Wye** installs extensions from a folder,
with no versions and no way to disable one (phase 13, Limits). A registry means network,
signing and trust decisions; a first step is versions and enable/disable for installed ones.

### 36. Calls and screen sharing

**Zed** has voice calls and screen sharing inside collaboration (through LiveKit). Out of
scope for Wye: real-time audio and video would need codecs that are not on the list of
allowed libraries.

### 37. Platforms: Windows, Metal, auto-update

**Zed** runs on macOS, Linux and Windows, with Metal on macOS, and updates itself.
**PyCharm** runs everywhere. **Wye** runs on macOS and Linux with OpenGL, which is deprecated
on macOS (phase 2, Limits). A Metal backend would replace only `src/gfx/renderer.c`.
Windows needs a new `src/platform` (processes, pseudo-terminals, file watching).
Auto-update needs signing and a release channel.

### 38. Accessibility and right-to-left text

**PyCharm** works with screen readers and has high-contrast themes; **Zed** has partial
screen-reader support. **Wye** draws everything itself, so screen readers see nothing, and it
has no bidirectional text (phases 2 and 3, Limits). Accessibility would need an
accessibility tree exported through the platform (`NSAccessibility` in `cocoa.m`). Right-to-
left text needs the Unicode bidirectional algorithm, which `src/base` could implement by
hand like the grapheme tables.

## Suggested order

1. **P0, items 1 to 4**: about two weeks together, and the editor feels complete. Items 1
   to 4 are done.
2. **Items 7, 8 and 5**: navigation inside and between files. Done, with item 6.
3. **Items 18, 19 and 17**: languages and files people open on the first day.
4. **Items 11 and 10**: Python and tests, which is what PyCharm users miss first.
5. **Items 14, 15, 12 and 13**: depth in servers, git and the debugger.
6. **Item 16**: the agent, following [AGENTIC_PROMPT.md](AGENTIC_PROMPT.md).
7. P2 by demand; P3 only with a reason.
