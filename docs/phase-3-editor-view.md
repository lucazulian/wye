# Phase 3: editor view

Wye becomes an editor: the display map, editing commands, keyboard, mouse, input methods, a
find bar, and other replicas' selections on screen. Code lives in `src/display`, `src/editor`
and `src/app`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): writing is comfortable in a file with emoji, CJK
characters and combining accents.

- Cursor movement, selection, deletion and layout treat a grapheme cluster as one unit and a
  wide character as two cells; this is covered by tests and a fuzzer.
- "Comfortable" needs a person at the keyboard. Editing was verified through the editor's
  functions (tests, fuzzing) and, since phase 4, through synthetic key, text and mouse events
  that take the same path as real ones (`make smoke`). A real keyboard, a real input method
  and how it feels are still untested. Try it on `tests/data/unicode.txt`.

## Layers

```
app/editor_view.c   draws rows, turns mouse input into commands        (needs a window)
editor/editor.c     selections, movement, editing, find, undo groups   (headless)
display/display_map.c   buffer text -> display rows and columns         (headless)
text/buffer.c       the CRDT buffer of phase 1
```

Everything below the view is tested without a window.

## Display map

`display_map.h` answers "what is on display row N" and converts between buffer offsets and
display points (row, column). It applies folds, inlays, tab expansion and soft wrap.

**A cell grid.** Columns are cells of a monospace grid: a grapheme cluster takes one cell, or
two for East Asian wide characters and emoji (`grapheme_width`, table generated from Unicode
17). The view draws each cluster at its cell, so hit-testing, wrapping and cursor placement
are exact and the same code will serve the terminal in phase 8. The price: proportional fonts
are not supported, and shaping does not cross cluster boundaries (see limits).

**One metric tree.** The plan describes one tree per layer. This implementation keeps a single
tree with one item per buffer line, holding the number of display rows that line takes (0 when
folded away) and a dirty flag; the summary adds lines, rows and dirty counts. Seeking by rows
or by lines is O(log n). The layout of a single line (clusters, columns, wrap points, inlays)
is computed on demand when a row is drawn or a coordinate converted, which costs one line.

**Following the buffer.** The buffer keeps a log of elementary text changes (`TextEdit`: where,
bytes and newlines removed and inserted). `dmap_sync` replays the entries it has not seen: the
lines an edit touched are replaced by fresh items and only those are laid out again. Local
edits, remote edits and undo all arrive the same way. The same log will feed tree-sitter and
language servers.

| Feature | Behaviour |
| --- | --- |
| Tabs | Expand to the next multiple of the tab width (default 4) |
| Soft wrap | At a column count; breaks after the last space, or anywhere if there is none |
| Folds | Hide the lines after a start line; anchored, so they follow edits; a cursor that lands in folded text unfolds it |
| Inlays | Text shown at an anchored offset that is not in the buffer; the cursor sits before it |

Lines are laid out up to 16,384 bytes; the rest of a longer line is not displayed.

## Editor

`editor.h` is every editing command as a function on an `Editor` (one view of a buffer).

- **Selections** are pairs of anchors, so they survive local and remote edits. Any number of
  them; overlapping ones merge. The last one added is the primary, which the view follows.
- **Movement** by grapheme, word, line, display row (keeping a goal column), page, document.
- **Editing** with all cursors at once: typing, newline with auto-indent, tab, indent and
  outdent of lines, deletion along any motion.
- **Brackets and quotes**: an opener inserts its closer when followed by white space or a
  closer; typing a closer that is already there steps over it; typing an opener over a
  selection wraps it; backspace inside an empty pair removes both; newline between a pair
  opens an indented block. `editor_matching_bracket` finds the partner of the bracket at the
  cursor (plain text scan: brackets in strings and comments count until phase 5).
- **Clipboard**: copy and cut take the selections, or whole lines when nothing is selected;
  pasting as many lines as there are cursors gives one line to each.
- **Undo**: typing within a second, with no cursor movement in between, is one undo step.
  Undo and redo restore the selections of that step. They only touch this replica's edits.
- **Find and replace**: literal or regular expression, case and whole-word options, results
  recomputed when the text changes, next/previous with wrap-around, replace one or all (one
  undo step). The regular expression engine is `base/regex.c`: Thompson NFA, linear time.
- **Folding** by indentation: the block of deeper-indented lines below the cursor's line.

`fuzz_editor` drives random commands and checks that selections stay ordered, disjoint and on
character boundaries, that the display map matches a fresh layout, and that undoing everything
returns the original document.

## View and input

- **Drawing** (`editor_view.c`): only visible rows, in three passes (backgrounds, line
  numbers, text and carets) so a frame stays at about 8 draw calls. Current line highlight,
  selections, find matches, the matching bracket pair, a fold marker, a blinking caret.
- **Remote selections**: every other replica's published selections are drawn in that
  replica's color (range and caret). `--demo-peer` runs a second replica in the same process
  that types and moves around, exchanging operations with the editor both ways.
- **Keyboard**: every command is a named action and a keymap table binds keys to names, per
  context (`editor`, `find`). Since phase 4 a `keymap.json` file overrides the defaults.
- **Text input and IME**: committed text goes through `editor_type`. Text being composed is
  drawn at the cursor, underlined, and the window system is told where the cursor is so the
  candidate window appears next to it.
- **Mouse**: click places the cursor, shift-click extends, alt-click adds a cursor (cmd-click goes to the definition since phase 6),
  double click selects a word and triple click a line, dragging extends by the same unit and
  scrolls when it leaves the view; the gutter selects lines.
- **Autoscroll** keeps the primary cursor in view with a three-line margin.
- **Find bar** (Cmd+F): two one-line fields that are themselves `Editor`s, so they get every
  editing command for free. Results update while typing.
- **Saving** (Cmd+S), a `*` for unsaved changes, reload from disk only when nothing is unsaved.
- **Status bar**: path, line and column, cursor count, and the frame-time meter.

### Default keys

Cmd is Command on macOS and Control elsewhere.

| Keys | Action |
| --- | --- |
| Arrows, Home, End, Page Up/Down | Move; with Shift, select |
| Alt+Left/Right | By word |
| Cmd+Left/Right, Cmd+Up/Down | Line start/end, document start/end |
| Backspace, Delete; with Alt or Cmd | Delete character; word; to line start/end |
| Tab, Shift+Tab | Indent, outdent |
| Cmd+Z, Cmd+Shift+Z | Undo, redo |
| Cmd+C, Cmd+X, Cmd+V, Cmd+A | Copy, cut, paste, select all |
| Alt+Cmd+Up/Down | Add a cursor above/below |
| Cmd+D | Select the word, then its next occurrence |
| Escape | Close the find bar, or back to one cursor |
| Cmd+F, Alt+Cmd+F | Find, replace |
| Cmd+G, Cmd+Shift+G | Next, previous match |
| In the find bar: Enter, Shift+Enter, Tab, Cmd+Enter | Next, previous, other field, replace all |
| In the find bar: Alt+Cmd+C / W / R | Toggle case, whole word, regular expression |
| Alt+Cmd+[ | Fold or unfold |
| Cmd+M | Jump to the matching bracket |
| Alt+Z | Toggle soft wrap |
| Cmd+S | Save |
| Cmd+= / Cmd+- / Cmd+0 | Font size |

## Verification

- `make test`: 8 editor tests and 6 display map tests, among them random local and remote
  edits with wrapping on, checked against a fresh layout. Passing under ASan + UBSan and TSan.
- `fuzz_editor`: 90 seconds, 1,812 command scripts, no failures (optimised ASan + UBSan build).
- The convergence run still passes after the buffer changes of this phase (120 s, 5 replicas).
- Frame time with the editable view, same 200,000-line file as phase 2: mean 1.7 ms, p99
  3.4 ms, max 7.0 ms; 98.8% of refreshes presented.
- Screenshots of scripted sessions were inspected: typed text with auto-indent, CJK and emoji
  on the grid, find bar with highlighted matches, soft wrap, a remote caret and remote edits.

## Limits

- Shaping is per cluster outside runs of plain ASCII, so scripts that join letters (Arabic)
  and ligatures that span clusters do not render correctly. No bidirectional text.
- Replacement text is literal: no `$1` references to regular expression groups.
- Searching copies the whole text and caps results at 200,000 matches.
- Changing the wrap width lays out the whole file again (the layout of unedited lines is not
  kept between wrap widths).
- Bracket matching and folding know nothing about syntax.
- Selection operations are no longer kept in the buffer's operation log: only the latest set
  per replica is kept, since cursor movement is frequent and old positions are worthless.
