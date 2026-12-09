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
| Ctrl+Shift+PageUp / PageDown | Move the tab left, right |
| Cmd+W | Close the tab |
| Cmd+N | New file |
| Cmd+Shift+N | New window, with no folder (File > New Window) |
| Cmd+S, Cmd+Shift+S, Alt+Cmd+S | Save, save as, save all |
| Ctrl+G | Go to line |
| Cmd+, | Open settings.json |
| Cmd+Q | Quit (asks when files are unsaved) |

The keys of phase 3 still apply inside an editor. Cmd is Command on macOS, Control elsewhere.
The mouse works on tabs (click, close button, middle click, drag), the tree, the dividers between
panes and the edge of the sidebar (drag to resize), and the wheel scrolls whatever is under it.

**As a macOS application.** `make app` builds `build/Wye.app`: a bundle with the name and the
icon the Dock and the Finder show. Drag it to `/Applications` or to the Dock. Started that
way there is no folder open: use File > Open Folder… (or Open Recent), or drop a folder on
the window. The logo is drawn by code (`src/app/icon.c`), so there is no image file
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

Every command is a named action (143 of them). Nothing is bound to a key in code: the keymap
is a list of bindings, each with a context (`editor`, `completion`, `menu`, `find`, `picker`, `tree`, `preview`, `image`, or none for
anywhere), and the first binding that matches the key and the focus wins.

- Defaults are compiled in. `keymap.json` in the configuration folder is read first, so its
  bindings win; `null` unbinds a key.
- A key is first looked up as the key itself with its modifiers. If nothing is bound to it
  and Shift is held, it is looked up again as the character it types with Shift on the
  current layout, without Shift. So `cmd-/` or `cmd-=` also work on layouts where those
  characters need Shift: Cmd+/ is Cmd+Shift+7 on an Italian keyboard. On a US layout nothing
  changes, since the key itself is always tried first. Characters typed with Option (`[` and
  `]` on an Italian keyboard) are not looked up this way, since Option is part of bindings.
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

## Menus

Added after phase 6, when the lack of them made the application started from the Dock nearly
unusable. Menus only name actions: what an item does, its shortcut and whether it is greyed
out come from the action table, the keymap and one function (`menus_enabled`). The tables are
in `src/app/menus.c`, and a menu item naming an action that does not exist stops the
application at start-up.

- **Menu bar** (macOS, native): Wye, File, Edit, Selection, View, Go, Window, Help, laid out
  like Zed's. Entries of Zed for things Wye does not have yet (project search, terminal,
  git, debugger, agent) are left to the phases that bring them. Help has the system's search
  over all items. There is no menu bar on Linux: the palette lists every command.
- **Shortcuts in the menu are for reading.** A key press goes to the keymap, which knows the
  context; the menu ignores it. So a binding changed in `keymap.json` shows up in the menu,
  and never runs twice.
- **About Wye** (`src/app/about.c`) shows the version, the commit and a Copy button, drawn by Wye
  like the rest. The version is set in `CMakeLists.txt`, the commit is looked up at every
  build; `wye --version` prints both.
- **Context menus** (right mouse button, drawn by Wye, the same on every platform):

| Where | Items |
| --- | --- |
| Editor | Go to definition, type definition, implementation, references; rename, format, code actions; cut, copy, paste; copy path, reveal in Finder, reveal in file tree |
| Tab | Close, close others, close to the right, close all; copy path, copy relative path; reveal in Finder, in file tree; split right, split down |
| File tree | New file, new folder; reveal in Finder; copy path, copy relative path; rename, move to Trash |

  Up, Down and Enter work in an open menu; any other key or a click outside closes it. A
  right click outside the selection moves the cursor there first.
  Later phases added their own: a Git and a Run menu, project search, terminal and git entries.

## Status bar

`src/app/status_bar.c`, modelled on Zed's. Everything in it can be clicked; the pointer shows
what an item does and its keys.

| Where | Items |
| --- | --- |
| Left | Sidebar; file tree; git panel; find in project; language servers (what each is doing, its log, restart); errors and warnings of the project, opening the Problems tab |
| Middle | The last message, or the problem on the cursor's line (a click goes to the next one), or what the language server is doing, or the file's path |
| Right | Branch (switch); line and column (go to line); language (choose another for this file, until it is closed); terminal; CPU and memory; frame meter |

**CPU and memory**, left of the frame meter, are Wye's own, sampled twice a second, with a
graph of the last 30 seconds each. CPU is a percentage of one core, as Activity Monitor
shows it, so it can pass 100% when several threads work. Its graph goes up to 100% or to
the highest sample. Memory is the physical footprint on macOS (Activity Monitor's "Memory"
column) and the resident size on Linux. Its graph is relative to the most it reached, so
growth shows. Programs Wye started (language servers, terminals, agents) are not counted.
`os_process_usage` in `platform/os.c` reads them; the meter is in `app/ui.c`.

**Performance panel.** A click on either meter (or View > Performance) opens a panel above
them with the last two minutes, one sample every half second, in four charts:
- frame time, with the mean bar and the longest frame behind it, fainter, and the 8 ms budget
  line; samples over the budget turn red;
- frames drawn per second, which drops to a few when nothing moves;
- CPU;
- memory.
Each chart shows the value now, the average and the peak, and its scale. A click on a meter
again, Escape, or a click elsewhere closes it. Drawn by `perf_draw` in `app/status_bar.c`.

**Telemetry.** With `"telemetry"` on in the settings, a Telemetry button sits left of the CPU
meter and opens a panel in the same place (opening one closes the other): latencies of input,
frames, commands, parses, language server requests, scans and git, the event log, and crash
and hang reports. Recording is in the headless `src/telemetry`; the panel is
`app/telemetry.c`. See [documentation/telemetry.md](../documentation/telemetry.md).

A lit icon means its panel is open. The bolt is yellow while a server starts or waits, red when
one could not be started.

## Previews

Added after phase 6, modelled on Zed's (`src/app/preview.c`, `src/app/markdown_view.c`).

**Images** open in a viewer: reduced to fit, or at their real size when smaller, on a checkered
background. Cmd+= and Cmd+- zoom (so does Cmd with the wheel, around the pointer), Cmd+0 shows
the real size, Cmd+Shift+0 fits; drag or scroll to move. A file changed on disk is shown again.
PNG is decoded by Wye (`src/base/png.c`); on macOS the system decodes JPEG, GIF (first frame),
WebP, BMP, TIFF, HEIC and icons as well.

**Markdown**: the eye at the right end of the tab bar (or Cmd+Shift+V) switches the tab to the
document as it reads, at the same place; the pencil goes back to the text. Alt+click on it, or
Alt+Cmd+V, opens the preview beside the text. It follows the typing and the editor's cursor. Headings,
lists, tables, quotes, code in the colors of its language, links and local images; clicking a
checkbox ticks it in the document, a link to a Markdown file opens that file's preview.
Its text is selected by dragging (a word with a double click, a line with a triple click, up
to the pointer with Shift+click, everything with Cmd+A) and copied with Cmd+C or the context
menu. The copy is plain text: a paragraph on one line, a line for each list item and line of
code, an empty line between blocks, tabs between the cells of a table.
Images from the network are not loaded: that would tell others what is being read.

**SVG** files open as text. The same eye, Cmd+Shift+V and Alt+Cmd+V show the picture the text
draws, in place or beside it, in the image viewer with its zoom keys; 100% is the size the file
states. The picture is drawn from the text as it is in the editor, saved or not, so it follows
the typing. While the text is not a valid SVG the last picture stays, and the status bar says
so. The context menu of the picture has Edit SVG.

The parser (`src/text/markdown.c`) covers CommonMark and GitHub's extensions in the parts
people use. Not covered: footnotes, math, Mermaid diagrams, most HTML. Text in a preview cannot
be searched yet; its selection is dropped when the page is laid out again (the text changed,
the pane was resized, an image arrived) and has no keyboard movement; checkboxes and images are
left out of a copy. SVG is drawn by the system, on macOS only: elsewhere the preview of an SVG
file says that it cannot be drawn, and SVG images inside Markdown are left out. An SVG is drawn
again in full after every change, one drawing at a time. `make smoke-preview` and `fuzz_preview`
test the viewer and the Markdown preview; the smoke run also selects the preview's text, copies
it and compares what is pasted, and changes a color in an SVG and looks for it in a screenshot
of the preview before the file is saved.

## File icons

The file tree and the file finder show an icon for each file, by name or extension, and for open
and closed folders. Each kind has a color of its own, and so have folders with a known role
(`src`, `tests`, `docs`, `build`...); `"file_icon_colors": false` draws them all in one color.
`"file_icons": false` brings the arrows back;
`"tab_icons": true` adds the icons to the tabs. Language logos are from Simple Icons (CC0, in
`third_party/simple-icons`), the others are in `icons/`. They are drawn at the size of the font
by `src/base/svg.c`. To add one: put the SVG in either folder and a rule in
`src/app/file_icons.c`.

## Files and folders

| Keys | Action |
| --- | --- |
| Cmd+O, Alt+Cmd+O | Open files, open a folder, with the system's dialog |
| Ctrl+R | Open a recent folder (also File > Open Recent) |
| Cmd+N, Alt+Cmd+N in the file tree | New file, new folder: a name, or a path whose folders are created |
| F2 in the file tree | Rename; tabs showing the file follow it |
| Cmd+X, Cmd+C, Cmd+V in the file tree | Cut or copy the selected entry, paste it into the selected folder |
| Cmd+D in the file tree | Duplicate, as "name copy.ext" |
| Cmd+Backspace in the file tree | Move to the Trash, after a question |
| Alt+Cmd+C | Copy the path of the file |

- **Opening a folder replaces the project in the same window.** The session of the old one is
  saved and that of the new one restored; unsaved changes are asked about first. A folder
  dropped on the window does the same. `<config>/recent.json` keeps the last twelve.
- **Moving and copying.** Drag an entry of the tree onto a folder to move it there; hold Alt
  to copy. Dropped on a file it goes to that file's folder, below the last row to the
  project's. A file or folder dropped from the system's file manager on the tree is copied
  in. The same commands are in the tree's context menu. Nothing is written over: a move onto
  a taken name is refused, a copy is named "name copy.ext", then "name copy 2.ext". Tabs of a
  moved file follow it.
- Files are never deleted, only moved to the Trash (the system's on macOS, the freedesktop
  one on Linux), so a mistake can be undone from there.
- The action `open-project:/path` is the one action that takes an argument.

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
    "show_whitespace": "none", // "selection", "boundary", "trailing" or "all" (true is "all")
    "show_sidebar": true,
    "sidebar_width": 240,
    "sidebar_position": "left", // or "right": where the panels go unless placed one by one
    "panel_positions": {        // each panel on a side: "left", "right", "top" or "bottom"
        "files": "left", "git": "left", "debug": "left", "collab": "left",
        "agent": "right", "extensions": "left", "terminal": "bottom"
    },
    "restore_session": true,
    "scroll": { "invert_vertical": false, "invert_horizontal": false }, // "invert": true for both
    "theme": "wye-dark"      // or "wye-light", or the name of a file in themes/
}
```

`show_whitespace` marks blank characters in a faint color: `·` for a space, `→` for a tab,
`¬` where a line ends. `"all"` marks every one; `"selection"` only those inside a selection;
`"boundary"` all but single spaces between words; `"trailing"` only those after the last
character of a line. Line ends are marked with `"all"` and `"selection"` only.

`panel_positions` puts each panel on a side of the window. Panels on the same side share a
dock, which shows one of them at a time; each dock is shown, hidden and resized on its own.
Docks at the left and the right take the whole height, those at the top and the bottom go
between them. The terminal goes on a side of the editors instead. A panel left out goes where
`sidebar_position` says, the terminal at the bottom. The sidebar toggle shows and hides the
dock of the files.

A theme is `themes/<name>.json`: `{ "name": "...", "colors": { "background": "#1e2127", ... } }`
with colors as `#rgb`, `#rrggbb` or `#rrggbbaa`. It starts from the dark theme and overrides
the colors it names (listed in `THEME_COLORS`, `workspace/config.h`). `"theme_overrides"` in
the settings changes colors on top of any theme; as in Zed, an object named after a theme holds
colors that apply only while that theme is chosen (`theme_apply_overrides`).

**Customizing the look, as in Zed.** Beside the general colors, a theme has derived colors
(`THEME_DERIVED_COLORS`) for one part each: the tab bar and its titles, borders and indicator,
pane dividers and the focused pane's border, the side docks' edge, the file tree's selection
and guides, the status bar, popups, the gutter and line numbers, whitespace marks, wrap
guides, git and diagnostic colors, and the terminal with its sixteen ANSI colors. A theme that
does not name one gets the value of the color it follows (`k_derived` in `config.c`, applied
by `theme_resolve` once the theme and the overrides are read), so older themes look the same.
`ThemeSpec.named` says which colors a theme gave. The settings add objects per part of the
window: `tabs` (font, size, git status, close button, indicator), `file_tree` (font, size,
indent), `status_bar` (font, size) and `terminal` (font, size, line height), each a `FontSet`
sharing the atlas of the text's (`app_update_fonts`); `active_pane_modifiers` (a border around
the focused pane, the others faded), `ui.border_width`, `wrap_guides` and
`current_line_highlight`. With Zed's names too: `gutter` (line numbers, fold marks, run
triangles, a minimum width), `relative_line_numbers`, `git.git_gutter`, the scroll margins
and `scroll_beyond_last_line` (read by `reveal_cursor` and `eview_max_scroll` through
`g_look`), `scrollbar.show`, `tab_bar.show`, `tabs.close_position`, a terminal's
`cursor_shape` (used while the program has not sent DECSCUSR) and
`max_scroll_history_lines`, and `"theme": { "mode", "light", "dark" }`:
`settings_theme_name` picks the theme, and the window reports the system's appearance
(`window_dark_appearance`, `EV_APPEARANCE` from SDL's theme event), so `"system"` follows it
while Wye runs. All of them are listed in
[settings.example.jsonc](settings.example.jsonc) and in `documentation/settings.md`.

**Keystrokes.** `"keystrokes"` shows the keys being pressed over the window, as KeyCastr's
default visualizer does: rounded bubbles (black at 80%, white text, 16 points) in a corner.
A pause of half a second, or a key with Cmd or Ctrl, starts a new bubble. Each bubble fades
2 s after its last key. The symbols are KeyCastr's, in its order: `⌃⌥⇧⌘`, then `↩ ⇥ ⇤ ⌫ ⌦ ⎋
␣ ⇡ ⇣ ⇠ ⇢`. Outside macOS they are words ("Ctrl+Shift+P"). `mode` chooses what is shown:
`"commands"` (keys with Cmd or Ctrl, the default), `"modified"` (any modifier) or `"all"`.
`position` puts the bubbles in one of six places (`"bottom-left"`, `"top-center"`...) and
`margin_x`/`margin_y` set the distance from the edges. Font, font size, timings, colors and
mouse clicks are settings too; [settings.example.jsonc](settings.example.jsonc) lists them all.
View > Toggle Keystrokes (Ctrl+Alt+Cmd+K, as in KeyCastr) shows or hides them until the
setting changes. Only the keys pressed in Wye are shown, not those of other programs. Logic
in `workspace/keycast.c` (tested), drawing in `app/keycast.c`.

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
- **Moving tabs.** Drag a tab by its title to another place in the tab bar, to another pane
  (its tab bar or its middle), or to the outer quarter of a pane to split it there. A pane
  left empty goes away. The same from the keyboard: `move-tab-left`, `move-tab-right`,
  `move-tab-to-next-pane` (View > Editor Layout, and the tab's context menu).
- **Pinned tabs.** `pin-tab` (the same menus) keeps a tab at the left of the bar, with a pin
  where the cross was; a click on the pin unpins. Close Others, Close to the Right and Close
  All leave pinned tabs open. Pins are saved with the session.

## Project

- Opening a folder makes it the project. Opening a file uses the folder of the nearest `.git`
  above it, or the file's own folder.
- **Scan** (`workspace/project.c`), on the thread pool: walks the folder, applies each
  folder's `.gitignore` to everything below it, never descends into ignored or excluded
  folders, never follows symbolic links, and produces an immutable snapshot in tree order.
  The UI replaces its snapshot only when the set of paths changed.
- **Exclusions**, as Zed's setting of the same name: `file_scan_exclusions` lists `.gitignore`
  patterns that the scan leaves out of every folder of the project, so they are missing from
  the file tree, the file finder and project search. The list replaces the default, which
  holds version control folders (`.git`, `.svn`, `.hg`, `.jj`, `.sl`, `.repo`, `CVS`) and
  files other tools leave everywhere (`.DS_Store`, `Thumbs.db`, `.classpath`, `.settings`),
  each as `**/name`; `[]` leaves out only what `.gitignore` files say. The patterns are a set
  of their own, so a `!` line in a `.gitignore` cannot bring an excluded path back. A changed
  list rescans the project at once. Design: `PROJECT_DEFAULT_EXCLUSIONS` in
  `workspace/project.h` is the default, `project_scan_folders` takes the list, and the setting
  keeps it as one pattern per line, at most 4 KB; a pattern that does not fit is dropped.
- **Inclusions**, as Zed's `file_scan_inclusions`: patterns in the same syntax for paths shown
  although a `.gitignore` hides them; exclusions still win. A hidden folder is entered only
  when it is included itself, and each path in it is judged on its own. Default `[]`, not
  Zed's `".env*"`, so secrets stay out of project search and the agent's reach. Design:
  `project_scan_folders` takes them as a third `IgnoreSet` and keeps a path that `.gitignore`
  hides when it matches; the setting has the same form and limit as the exclusions.
- **Watching** (`platform/watch.c`): FSEvents on macOS, with file events and bursts coalesced
  over 0.3 s. The watcher passes the changed paths, relative to the folder it watches, or none
  when anything may have changed (dropped events, a subtree to rescan, a path spelled outside
  the folder). A change triggers a new scan, a check of every open file and a git refresh.
  When every changed path is excluded (`ignore_match_within`: a folder above it is excluded,
  or the path is whatever its kind), there is no scan, only the git refresh, since a commit
  changes nothing but `.git`. The watchers' threads match against a copy of the exclusions,
  replaced under a lock when the setting changes. Elsewhere it falls back to rescanning every
  three seconds.
- **File tree**: folders open and close with the mouse or the arrow keys; the open file is
  marked; the expanded folders are part of the session.
- **File finder**: fuzzy match over every file path of the snapshot, best 500 shown.
- **Add Folder to Project…** (File menu, and the file tree's context menu), as in Zed: another
  folder joins the project. The file tree then shows one top-level row per folder, the
  project's own first, each open until closed; the added ones have a line above them. "lib 2" is used when the name is already taken. File
  finding and project search cover it, and its own `.gitignore` files apply. **Remove Folder
  from Project** (in the tree's context menu, on any entry of that folder) takes it out again
  and deletes nothing. The action `add-folder-to-project:/path` adds a folder without the
  dialog. A folder that is already in the project, or holds it, is refused.
  Design: the scan mounts each folder in the same snapshot (`project_scan_folders`). Its
  entries' paths start with its name and carry a `mount` number. The project folder's own
  row is an entry with an empty path, and its entries move one level down. `project_abs_path` and
  `project_rel_path` convert between those paths and absolute ones. Each folder has its own
  watcher.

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
sidebar, the expanded folders and the folders added to the project. Written on quit and every 30 seconds; restored when a
folder is opened and `restore_session` is on. Files that no longer exist are skipped and
panes left empty by that are folded away. Unsaved, untitled buffers are not restored.

## Verification

- **Scripted input.** `--script FILE` feeds key, text, mouse and scroll commands that become
  the same `Event` values the window system produces, so key dispatch, focus, mouse routing
  and every panel run for real. `--hidden` keeps the window off screen. This also closes the
  gap left in phase 3, where input was only tested below the event layer. What it still does
  not cover is the translation of real SDL events, a real input method, and how it feels.
- **`make smoke-menus`** chooses items of the menu bar (on macOS through the real menu
  objects), opens the three context menus with the right button, creates, renames and
  trashes files from the tree, switches to a second folder and back through the recent ones,
  and compares what is on disk. Trashed files go to a folder of the test.
- **`make smoke-keycast`** drives the keystrokes overlay twice and compares its state as
  text (`keycast-state` in a script: on or off, each bubble with its opacity, the font's
  size). With the default settings: nothing shown before the toggle, only keys with Cmd, each
  in its own bubble, all of them gone after the fade, hidden by its own key and shown again
  from the View menu. With `"keystrokes"` turned on in `settings.json`, mode `"all"`, mouse
  clicks and 24 points: typed keys joined into one bubble, a command starting the next, a
  Cmd-click, and the size reaching the font. The pixels are only kept as screenshots; what
  the bubbles look like is still checked by eye.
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
- The look settings (`config_settings_areas`) and derived theme colors
  (`config_theme_derived`) are unit-tested. A hidden scripted run with tabs, file tree,
  status bar and terminal fonts, a 3-point border, `active_pane_modifiers`, wrap guides, the
  gutter mode of `current_line_highlight` and a dozen derived colors overridden was checked
  on a screenshot. The cross shown only under the pointer, `close_button: "hidden"`, and
  terminal text in a font of its own (the shell printed nothing) were not checked by eye.
- `make test`: 133 tests, including layout, project scan with nested `.gitignore` files,
  settings, keymap and theme parsing with broken input. ASan + UBSan and TSan. Later,
  `project_scan_exclusions` and `config_settings_file_scan_exclusions`: the default list, a
  list of one's own on an added folder, an empty one, a `.gitignore` that tries to undo an
  exclusion, and settings that are not patterns or do not fit. `project_scan_inclusions`,
  `config_settings_file_scan_inclusions` and `ignore_match_within_folders_above`: included
  files and folders, exclusions winning over inclusions, and which watched paths count as
  excluded.
- Frame time with the full workspace, 200,000-line file: mean 1.9 ms, max 5.9 ms, 99.5% of
  refreshes presented.

Two bugs found by the scripted runs and fixed: a use-after-free when an action replaced the
tab that received the key, and the project root resolving to an enclosing repository when a
folder was named explicitly. A third was found in phase 6: a relative path on the command line
was taken from the project's root instead of the working folder, so `wye main.c` inside `src/`
opened a new, empty file.

## Limits

- The file tree moves and copies one entry at a time. Language servers and git are not told
  of a move. A move between two file systems fails. Dropping from the system's file manager
  onto the tree has not been tried by hand.
- The native menu bar has been exercised through the real menu objects in scripted runs, but
  not yet clicked by hand. The open dialogs cannot be scripted at all.
- No "Close Project": opening a folder replaces the current one. For another project at the
  same time, use File > New Window.
- Folders added to the project stay outside the project folder's boundary. The agent's
  tools, collaboration guests, tasks, git and language servers see only the project
  folder. Rename and Move to Trash are refused on an added folder itself, but work inside it.
- Tabs do not move between the terminal dock and the editors, nor between windows. Cmd+W
  closes a pinned tab like any other.
- Files load on the main thread: a very large file blocks the window while it opens.
- Only `.gitignore` files inside the project and `file_scan_exclusions` are read, not
  `.git/info/exclude` or the global ignore file. An inclusion does not look inside a hidden
  folder that is not included itself.
- The file watcher still receives changes in excluded folders; they only skip the scan. A
  change to an excluded folder itself, when its pattern only matches folders, still scans.
- File watching on Linux is the polling fallback. The Linux application has only run in a
  container with a virtual display.
- `soft_wrap` in the settings applies to tabs opened afterwards.
- One window per process. New Window starts Wye again, detached, with no folder, so
  windows share no state: each has its own language servers and agent threads.
  How the Dock shows a second process of `Wye.app` has not been checked.
- The layout engine handles the window frame; panels position their own contents by hand.
