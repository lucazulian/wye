# Accessibility

Wye draws its whole window itself, so the system sees one empty view unless Wye says what is in
it. With a screen reader running, Wye describes the window as a tree of what it shows: regions,
buttons, fields, lists, tabs, tables and the text of the editors. It says what happens away from
the cursor, and every region and control can be reached with the keyboard alone.

![Accessibility Help open in an editor, and the keyboard on a button of the tab bar, ringed](screenshots/accessibility.png)

On macOS the tree is given to VoiceOver through the system's accessibility interface. On Linux
it is given to Orca through AT-SPI (see "Linux" below). Short sounds can say what a line has
(see "Sounds"). The Linux side and the sounds are built and checked by tests, not yet by a
person with Orca: see Limits.

## What a screen reader is told

The tree is made while a frame is drawn, by the code that draws, so what is said is what is on
screen. It is made only while a screen reader runs, when the settings ask for it, or after a
command that moves between controls; otherwise a frame costs nothing more. With the tree made,
`wye --bench 5` on a file of 2,100 lines (optimised build, a hidden window, an Apple M3 Pro
laptop) drew its frames in 1.3 ms at the median and about 4 ms at the 99th percentile, with or
without it: the difference was smaller than that between two runs, and no frame passed the
8 ms of the budget.

| Part of the window | What it is for a screen reader |
| --- | --- |
| The window | A window named after the project, holding the regions |
| Editors | A group; each pane a group with its tab bar's buttons, its tabs (selected, position, `modified` or `pinned`) and what the tab shows |
| A text editor | A text area named after the file, with its text, cursor and selection |
| A side panel | A group named after the panel (Project files, Git, Debugger, Collaboration, Agent, Extensions, Outline, Database), with the tabs of its header |
| The file tree | A tree; each row a tree item with its level, its place among the rows, expanded or collapsed, selected |
| The outline | A tree of the symbols, each with its level and place |
| The git panel | A list of the changed files, each saying what happened to it and whether it is staged, a checkbox to stage it, the commit message as a text area, the commit button |
| The terminal dock | A group named Terminal |
| The status bar | A group; each item a button named by what it does, with what it shows as its value (`Go to Line`, `12:4`) and its key; the message in the middle as a text |
| A picker (palette, file finder, any list that asks) | A dialog with its field and a list; each item says its place (`3 of 17`) |
| A context menu | A menu; each row a menu item with its key, dimmed when it cannot be chosen |
| The find bar | A group with its fields, its option buttons and the count of matches |
| A grid or a spreadsheet | A table; the rows in view, each cell named by its column and saying its value, the header a row of its own |
| The Containers and Kubernetes graphs | The projects or namespaces as groups, each card a button named after its container or object, saying its state or health |
| A Mermaid diagram in the Markdown preview | A picture named by its `accTitle` line, described by its `accDescr` line or block, saying its kind |
| A picture in the Markdown preview | A picture named after its file |
| An image, PDF, circuit board or 3D model tab | A group named after the file (see Limits) |

Buttons, checkboxes and text fields say what they are wherever they are drawn: every panel that
uses Wye's controls ([Interface controls](interface.md)) is described without code of its own.
A button that shows an icon alone is named by what it does.

A list declares the rows on screen, with the count of all of them and each row's place, so a
list of a hundred thousand rows costs what its visible rows cost.

### Text

A text editor answers the questions a screen reader asks from the text as it was when the frame
was drawn: its length, a range of it, the line of an offset, the range of a line, the
selection, where a range is on screen, the offset at a point. The cost of each does not depend
on the size of the file.

- Lines are the buffer's lines. Soft wrap, inlay hints and folds do not change offsets; a line
  that starts a fold is announced as `folded, N lines` when the cursor reaches it.
- Offsets are converted to what the system counts in (UTF-16 units on macOS) where Wye meets
  it, and are clamped: a request past the end of the text, or inside a character, is answered
  for the nearest valid place or refused.
- With several cursors the first one's selection is reported, and the number of cursors is
  announced when it changes (`3 cursors`).
- Asked for the whole text of a file, Wye gives at most the first 1 MiB of it, cut at the end
  of a line; a single range is at most 256 KiB. A screen reader reads by line, word and
  character, which are never cut.

### Requests

A screen reader can press a control, move the keyboard to it, open its menu, set the selection
of a text and set the value of a field. Each request is carried out on the main loop, through
the same path a click or a named action takes. A request for something no longer on screen, for
a disabled control, or for an edit of a read-only text is refused.

## Announcements

What changes away from the cursor is said once, in words.

| What | Said | Setting under `announce` |
| --- | --- | --- |
| A file saved | The status bar's message (`saved PATH`) | `save` |
| The cursor reaching a line with a diagnostic | `error: MESSAGE` (or `warning`, `info`, `hint`) | `diagnostics` |
| The completion selected | Its label, detail and place: `printf, int (const char *, ...), 2 of 9` | `completion` |
| A match selected in Find | `3 of 17`, or `no results` | `find` |
| A message of the status bar | The message | `notifications` |
| A task or a run of tests ending | `LABEL: done (0)`, `tests: 4 passed, 1 failed, 0 skipped` | `tasks` |
| An agent's answer ending, failing, or waiting for permission | `THREAD: answer finished`, `THREAD: failed`, `THREAD: waiting for permission` | `agent` |
| Somebody joining or leaving a shared project | `NAME joined`, `NAME left` | `collaboration` |

Always said, whatever the settings: the item selected in a picker with its place, the row of a
context menu, the region or control the keyboard moved to, the number of cursors, a folded
line, and Tab changing its meaning.

## The keyboard

| Key | Action | What it does |
| --- | --- | --- |
| Alt+F6 | `focus-next-region` | Moves the keyboard to the next region: editors, each side panel shown, the terminal, the status bar. Says its name |
| Alt+Shift+F6 | `focus-previous-region` | The same, backwards |
| Alt+F7 | `focus-next-control` | Moves to the next control of the region: its buttons and fields, and of each list its selected row. Says it |
| Alt+Shift+F7 | `focus-previous-control` | The same, backwards |
| Ctrl+M (macOS), Ctrl+Alt+M (elsewhere) | `toggle-tab-moves-focus` | Tab and Shift+Tab move between controls instead of indenting, or indent again. Says which |
| Shift+F10 | `context-menu` | Opens the context menu of what has the keyboard: at the cursor, on the tree's row, on the control |
| Alt+F2 | `read-as-text` | Opens what has the focus as a read-only text |
| Alt+F1 | `accessibility-help` | Opens a text that says where the focus is and which keys apply there |
|  | `accessibility-where` | Says what has the keyboard |

All of them are in Help > Accessibility; Accessibility Help is in the Help menu itself, and Read
as Text is also the first row of an editor's context menu.

A control the keyboard is on shows a ring in the accent color. Enter or Space presses it,
Escape gives the keyboard back to where it was, and a key that types does the same and is then
typed. A region's own keys go on working: arrows in the file tree, in the lists and in the
graphs.

Reaching what the pointer shows, without the pointer:

| What | How |
| --- | --- |
| The hover of a word | `hover` (Cmd+I), then Read as Text |
| The diagnostic of a line | Announced on reaching the line; `next-problem` (F8) goes to the next; Read as Text for all of the line's |
| The change of a line against the last commit | Read as Text on the line; `git-next-change` goes to the next |
| What a button does | Its name and key are said on reaching it with Alt+F7 |

## Read as Text

Read as Text (`read-as-text`, Alt+F2) opens what the focus holds in a read-only tab, to move
through with the ordinary keys by character, word and line. In order, the first that applies:

1. the hover that is open;
2. the completion selected, with its detail and documentation;
3. the control the keyboard is on, with its description;
4. the last answer of the agent, in the agent's panel;
5. the screen of a terminal;
6. a grid or a spreadsheet, its rows as lines;
7. the diagnostics of the cursor's line;
8. the change of the git gutter under the cursor: what was there, then what is;
9. the last message of the status bar.

## Linux

Orca reads applications through AT-SPI, which is spoken over D-Bus. Wye has its own small D-Bus
client for it (no library is linked): at the first frame it asks the session bus
(`DBUS_SESSION_BUS_ADDRESS`, or `$XDG_RUNTIME_DIR/bus`) whether a screen reader is on and where
the accessibility bus is, registers there as an application, and from then on answers what Orca
asks about each node of the tree and sends a signal for each change. All of that happens on a
thread of its own, so a slow or absent bus never holds the window up: without a session bus, or
without `at-spi2-core` running, nothing is published and `"auto"` stays off.

| The tree's | Is, for AT-SPI |
| --- | --- |
| The process | An application, with one frame per window |
| A node | An object with a role, a name, a description, states, its place among its parent's children, and `level`, `posinset`, `setsize`, `rowindex`, `colindex` and `keyshortcuts` as attributes |
| A node with a value | The value joins the name (`a.c, modified`); a cell's name is its content and its description the column's name |
| Press and the context menu | The actions `click` and `menu` |
| An editor, a field | The Text interface, counted in characters: by character, word and line, the caret, the selection, the place of a range on screen. A field also takes a whole new value |
| A change of the tree | `ChildrenChanged`, `StateChanged` (focused, selected, checked, expanded, busy, enabled), `PropertyChange` of the name, `TextChanged`, `TextCaretMoved`, `TextSelectionChanged` |
| An announcement | The `Announcement` signal, which Orca speaks (AT-SPI 2.46 or later) |

What Orca asks to be done (a press, the focus, a caret, a selection) is checked against the
tree as it is now and carried out by the window as a key or a click would be.

## Sounds

A short sound says what the line the cursor has just reached holds, without a word: an error
(two notes, falling), a warning (one note), a breakpoint (two short high ticks), folded lines
(two notes, rising). A line with several plays them in that order; an error silences the
warning of the same line. They are played once per line reached, not while the cursor moves
within it.

With `"play": "auto"` they are heard while a screen reader is told; `"on"` plays them for
anyone, `"off"` for no one. The sounds are made by Wye (no files), and played on the system's
default output, which is opened at the first sound.

## Settings

```jsonc
{
    "accessibility": {
        // Whether the window is described to a screen reader: "auto" (while one runs),
        // "on" or "off". default: "auto"
        "screen_reader": "auto",
        // Tab and Shift+Tab move between controls instead of indenting. Toggle Tab Moves
        // Focus changes it for the window until the setting changes. default: false
        "tab_moves_focus": false,
        // What is said when it happens. Each true or false; default: all true
        "announce": {
            "diagnostics": true,   // the diagnostic of the line the cursor reaches
            "completion": true,    // the completion selected
            "find": true,          // "3 of 17" while finding
            "save": true,          // a file saved
            "notifications": true, // the messages of the status bar
            "tasks": true,         // a task or a run of tests ending
            "agent": true,         // an agent's answer ending, or waiting for permission
            "collaboration": true  // somebody joining or leaving
        },
        // The sounds of what a line has.
        "sounds": {
            // "auto" (while a screen reader is told), "on" or "off". default: "auto"
            "play": "auto",
            // How loud, 0 to 100. default: 50
            "volume": 50,
            // Each sound, true or false; default: all true
            "error": true,      // a line with an error
            "warning": true,    // a line with a warning and no error
            "breakpoint": true, // a line with a breakpoint
            "fold": true        // a line that hides folded lines
        }
    }
}
```

They are in the Settings tab under Accessibility.

## Limits

- **Not yet checked by a person with a screen reader.** What a machine checked: the tree, its
  comparison and the text queries with unit tests, property tests, a fuzz target (`fuzz_a11y`)
  and a mutation run; what the window declares, the keyboard commands and the announcements with
  the application tests of `tests/app/accessibility/` and `make smoke-a11y`, all on hidden
  windows that publish nothing. The macOS bridge (`src/platform/accessibility_cocoa.m`)
  compiles and is not run by any test: what VoiceOver says, in which order, and whether its
  cursor follows, is still to be heard by a person.
- **Linux: built, never run with Orca.** The D-Bus messages, the answers to AT-SPI's calls and
  the signals are checked by unit tests and a fuzz target (`fuzz_dbus`), and the connection by
  a test that plays both buses over Unix sockets; all of it also runs on Linux in CI. No test
  talks to a real `dbus-daemon`, registry or Orca, and the file that joins the bridge to the
  window (`src/platform/accessibility_atspi.c`) is compiled only where the application is built
  on Linux, which CI does not do: what Orca says is still to be heard by a person.
- On Linux: only buses at a Unix socket path are reached (not abstract sockets, not TCP); a bus
  that hangs up is not looked for again until Wye restarts; keys are not reported to the
  registry, so Orca's own key commands need a desktop that gives it the keyboard (as GNOME
  does); where the system does not say where a window is (Wayland), screen coordinates are the
  window's own. The Table, Selection and Value interfaces are not served: a grid's cells say
  their row and column as attributes. `InsertText`, `DeleteText`, `CutText` and `PasteText`
  are refused: text is edited with the keyboard.
- **Sounds: not yet heard by a person.** Their samples and which of them a line plays are
  checked by unit and application tests; a hidden window plays nothing, so no test opens an
  audio device. The sounds for an error and a warning are checked by unit tests alone, since
  the application tests run without language servers. There are four sounds and no others (no
  sound for a task ending, a save or a change mark), the output device cannot be chosen, and
  once opened it stays open until the window closes.
- A hidden window (a script's or a test's) publishes nothing to the system.
- Typing with an input method is not told apart from other edits: the composed text is said by
  the system's input method, the edit by the change of the value.
- The terminal is a group with a name, not a text: its output is read with Read as Text, and
  new output is not announced.
- The debugger's, collaboration's, agent's, extensions' and database's panels are described by
  their buttons, checkboxes and fields. Their own rows (variables and frames, people, the
  transcript of a thread, catalog entries) are not tree items yet; the agent's last answer is
  read with Read as Text.
- The Settings tab is described by its controls, each named by its setting's key.
- Notebooks, the hex editor, the review and the compare tabs are groups named after their file,
  with the controls they draw.
- The links between cards of the Containers and Kubernetes graphs are not told; a card's detail
  says what it depends on. Charts say no numbers.
- A picture, a PDF page, a circuit board and a 3D model are named and nothing more: what they
  show is not described. A picture in Markdown is named by its file, not by its alternative
  text.
- Completion and hover popups are announced and read as text; they are not nodes of the tree.
- Folded lines, change marks and the excerpts of a multibuffer are part of the text as it is in
  the buffer; only a fold is announced.
- The blame column (`git-toggle-blame`) is drawn and not told: who changed a line is not
  reachable without the pointer yet. The minimap, the scrollbars' marks and the tab bar's close
  buttons are for the pointer alone; closing a tab is `close-tab`.
- Drawing code is not reached by the mutation run or by a property: `src/app/a11y.c` is covered
  by the application tests alone.
