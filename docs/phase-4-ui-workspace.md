# Phase 4: UI and workspace

Wye becomes a workspace: a project folder, a file tree, panes with tabs, a command palette, a
fuzzy file finder, settings, keymap and themes in files, safe saving and session restore. Code
lives in `src/ui`, `src/workspace`, `src/platform/watch.c` and `src/app`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): Wye has been developed inside Wye for a full
week.

- That is a test only its user can run, and it has not started. What exists is everything
  the phase lists, verified with synthetic input (see [Verification](#verification)).
- Syntax highlighting arrived with phase 5, which removes the most likely reason a week of
  self-hosting would have been uncomfortable.

## Using it

```sh
build/release/wye .                 # open a folder as a project (restores its session)
build/release/wye src/app/main.c    # open a file; its project is the nearest .git above it
```

| Keys | Action |
| --- | --- |
| Cmd+P | Find a file by fuzzy name |
| Cmd+Shift+P | Command palette: every action, with its key |
| Cmd+B, Cmd+Shift+E | Show or hide the sidebar; move focus to the file tree |
| Cmd+\, Cmd+Shift+\ | Split right, split down (a second view of the same file) |
| Cmd+K | Focus the next pane |
| Cmd+Shift+] / [, Ctrl+Tab | Next, previous tab |
| Cmd+W | Close the tab |
| Cmd+N | New file |
| Cmd+S, Cmd+Shift+S, Alt+Cmd+S | Save, save as, save all |
| Ctrl+G | Go to line |
| Cmd+, | Open settings.json |
| Cmd+Q | Quit (asks when files are unsaved) |

The keys of phase 3 still apply inside an editor. Cmd is Command on macOS, Control elsewhere.
The mouse works on tabs (click, close button, middle click), the tree, the dividers between
panes and the edge of the sidebar (drag to resize), and the wheel scrolls whatever is under it.

**As a macOS application.** `make app` builds `build/Wye.app`: a bundle with the name and the
icon the Dock and the Finder show. Drag it to `/Applications` or to the Dock. Started that
way there is no folder open; drop a file or folder on the window, or use Cmd+P after opening
one from a terminal. The logo is drawn by code (`src/app/icon.c`), so there is no image file
to keep; the running application also sets it as its Dock icon when started from a terminal.

## Architecture

```
app/main.c         start-up, event loop, input routing, scripted input
app/workspace.c    documents, panes and tabs, project, settings, session, every action
app/panels.c       window layout, tab bars, file tree, picker, find bar, status bar
ui/layout.c        flexbox-style layout                                    (headless)
workspace/         project scan, .gitignore rules, settings/keymap/themes  (headless)
platform/watch.c   file watching
```

**Immediate mode.** The open decision "immediate-mode or retained UI" is settled: immediate.
Every frame the application lays out the window, draws it from its own state and hit-tests the
rectangles it just computed. There is no widget tree to keep in step with the data.

**Layout** (`ui/layout.h`). Boxes are rows or columns; each axis is a fixed size, the size of
the children, or a share of the space left over; boxes have padding and gaps. Two passes:
sizes bottom-up, positions top-down. It lays out the window frame (sidebar, panes, status
bar); the pane tree divides its own rectangle by each split's ratio.

**Focus** is one value: the editor, a find field, the picker, or the file tree. It selects
which editor receives typing and which keymap context applies.

## Actions, keymap, palette

Every command is a named action (112 of them). Nothing is bound to a key in code: the keymap
is a list of bindings, each with a context (`editor`, `completion`, `find`, `picker`, `tree`, or none for
anywhere), and the first binding that matches the key and the focus wins.

- Defaults are compiled in. `keymap.json` in the configuration folder is read first, so its
  bindings win; `null` unbinds a key.
- The palette lists every action with its current key and filters with fuzzy matching.
- The picker behind the palette is the one widget for choosing things: commands, files, a
  question with fixed answers (save conflicts, unsaved changes), or a line of text (go to
  line, save as). Its query field is an `Editor`, like the find fields.

```jsonc
// keymap.json
[
    { "context": "editor", "bindings": { "cmd-d": "select-next-occurrence", "f5": "save-all" } },
    { "bindings": { "cmd-q": null } }
]
```

## Settings and themes

The configuration folder is `$WYE_CONFIG_DIR`, else `$XDG_CONFIG_HOME/wye`, else
`~/.config/wye`. Files are JSON with comments and trailing commas. Missing files and keys keep
their defaults, unknown keys are ignored, and a file that does not parse changes nothing and
reports the line and column in the status bar.

```jsonc
// settings.json
{
    "font_size": 13,
    "font": "",              // path of the primary font; empty for the built-in choice
    "tab_width": 4,
    "indent_width": 4,
    "use_tabs": false,
    "soft_wrap": false,
    "show_sidebar": true,
    "sidebar_width": 240,
    "restore_session": true,
    "theme": "wye-dark"      // or "wye-light", or the name of a file in themes/
}
```

A theme is `themes/<name>.json`: `{ "name": "...", "colors": { "background": "#1e2127", ... } }`
with colors as `#rgb`, `#rrggbb` or `#rrggbbaa`. It starts from the dark theme and overrides
the colors it names (27 are defined, listed in `workspace/config.h`).

**Reload.** Saving one of these files from Wye applies it at once. Changes made by another
program are picked up within a second.

## Panes, tabs, documents

- The pane tree: a pane holds tabs or is split in two, side by side or stacked, with a
  draggable divider. Closing the last tab of a pane removes the pane.
- **One buffer per file.** Opening a file that is already open, in another pane or by
  splitting, creates a second view of the same document: its own cursors, scroll position,
  folds and wrap, the same text and the same undo history. Each view restores its own
  selections on undo.
- A tab shows a dot for unsaved changes and turns yellow when its file changed or vanished
  on disk.
- An untitled, untouched tab is replaced by the first file opened.

## Project

- Opening a folder makes it the project. Opening a file uses the folder of the nearest `.git`
  above it, or the file's own folder.
- **Scan** (`workspace/project.c`), on the thread pool: walks the folder, applies each
  folder's `.gitignore` to everything below it, never descends into ignored folders or
  `.git`, never follows symbolic links, and produces an immutable snapshot in tree order.
  The UI replaces its snapshot only when the set of paths changed.
- **Watching** (`platform/watch.c`): FSEvents on macOS, with bursts coalesced over 0.3 s. A
  change triggers a new scan and a check of every open file. Elsewhere it falls back to
  rescanning every three seconds.
- **File tree**: folders open and close with the mouse or the arrow keys; the open file is
  marked; the expanded folders are part of the session.
- **File finder**: fuzzy match over every file path of the snapshot, best 500 shown.

## Saving and conflicts

- Saving writes to a temporary file and renames it, as since phase 1.
- A file that changed on disk is reloaded by itself when the buffer has no unsaved changes
  (the reload is one undoable edit).
- With unsaved changes the tab is marked and the next save asks: overwrite the file, reload
  it and discard the changes (undo brings them back), or cancel. Nothing is overwritten
  without the question.
- Closing a tab that holds the last view of an unsaved file asks: save, discard, or cancel.
  So does quitting.
- A file that does not exist yet opens empty and is created by the first save.

## Session

Per project, in `sessions/<hash of the project path>.json`: the pane tree with its ratios,
the tabs of each pane with cursor, scroll position and wrap, the active tab and pane, the
sidebar and the expanded folders. Written on quit and every 30 seconds; restored when a
folder is opened and `restore_session` is on. Files that no longer exist are skipped and
panes left empty by that are folded away. Unsaved, untitled buffers are not restored.

## Verification

- **Scripted input.** `--script FILE` feeds key, text, mouse and scroll commands that become
  the same `Event` values the window system produces, so key dispatch, focus, mouse routing
  and every panel run for real. `--hidden` keeps the window off screen. This also closes the
  gap left in phase 3, where input was only tested below the event layer. What it still does
  not cover is the translation of real SDL events, a real input method, and how it feels.
- **`make smoke`** runs `tests/app/smoke.script` on a throwaway project under ASan and UBSan:
  file finder, typing with CJK and emoji, undo, find and replace, multiple cursors,
  clipboard, splits, tab switching, clicks, double click, drag selection, wheel, file tree by
  mouse and keyboard, palette, go to line, wrap, fold, save all, save as, closing tabs, quit.
  It then checks the files on disk. It needs a display, so CI runs it on macOS only and does
  not fail the build on it.
- Screenshots of scripted sessions were inspected: finder and palette, two panes after a
  split, session restored on the next launch, a theme and font change applied on save, a
  user key binding, the save-conflict question after an external change, the unsaved-changes
  question, and a file created by another process appearing in the tree.
- `make test`: 133 tests, including layout, project scan with nested `.gitignore` files,
  settings, keymap and theme parsing with broken input. ASan + UBSan and TSan.
- Frame time with the full workspace, 200,000-line file: mean 1.9 ms, max 5.9 ms, 99.5% of
  refreshes presented.

Two bugs found by the scripted runs and fixed: a use-after-free when an action replaced the
tab that received the key, and the project root resolving to an enclosing repository when a
folder was named explicitly. A third was found in phase 6: a relative path on the command line
was taken from the project's root instead of the working folder, so `wye main.c` inside `src/`
opened a new, empty file.

## Limits

- The file tree only opens files: no create, rename, delete or drag.
- Tabs cannot be reordered or dragged between panes.
- Files load on the main thread: a very large file blocks the window while it opens.
- Only `.gitignore` files inside the project are read, not `.git/info/exclude` or the global
  ignore file.
- File watching on Linux is the polling fallback. The Linux application has only run in a
  container with a virtual display.
- `soft_wrap` in the settings applies to tabs opened afterwards.
- One window per process.
- The layout engine handles the window frame; panels position their own contents by hand.
