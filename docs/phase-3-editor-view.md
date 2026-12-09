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
| Folds | Hide the lines after a start line; anchored, so they follow edits; a cursor that lands in folded text unfolds it; lines added right after a fold's last line stay out of it |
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
| Cmd+/, Alt+Cmd+/ | Toggle comment, toggle block comment (Edit menu, editor's context menu) |
| Ctrl+Cmd+Up/Down | Move the lines up/down (Edit > Lines) |
| Alt+Shift+Down/Up | Duplicate the lines below; the cursor goes to the lower or stays on the upper copy |
| Cmd+Shift+K | Delete the lines |
| Ctrl+J | Join the lines, or the line with the next |
| Cmd+Enter, Cmd+Shift+Enter | Insert a line below/above, with the line's indentation |
| Cmd+Z, Cmd+Shift+Z | Undo, redo |
| Cmd+C, Cmd+X, Cmd+V, Cmd+A | Copy, cut, paste, select all |
| Alt+Cmd+Up/Down | Add a cursor above/below |
| Cmd+D | Select the word, then its next occurrence |
| Cmd+Shift+L | Select every occurrence of the selection, or of the word as a whole word |
| Alt+Enter in the find bar | Select every match, and go back to the editor |
| Alt+Shift+Cmd+arrows, Alt+drag | Column selection; Alt+click adds a cursor |
| Escape | Close the find bar, or back to one cursor |
| Cmd+F, Alt+Cmd+F | Find, replace |

**Line commands** act on every line a selection touches; a selection ending at the start of a
line leaves that line out. Each is one undo step, and selections on lines next to each other
move as one block. Moving keeps the selections on the moved text and does nothing at the top,
or at the last line (not onto the empty line after a final newline). Deleting keeps each
cursor's column on the line that takes the place of the deleted ones. Joining turns the line
break, the trailing blanks before it and the next line's indentation into one space, and
into nothing next to a blank line. A cursor goes to the place of the join; a selection keeps
its text. Alt+Up/Down are already Expand and Shrink Selection, so moving lines is
Ctrl+Cmd+Up/Down. In a list of excerpts the line commands are refused, since its lines come
from different files. `editor_move_lines`, `editor_duplicate_lines`, `editor_delete_lines`,
`editor_join_lines` and `editor_insert_line` in `src/editor/editor.c`.

A closed fold counts as one line for moving, duplicating and deleting. A line moves past a
whole fold instead of into it. A selection on a fold's first line moves, copies or deletes the
whole fold. Folds that move stay closed, nested ones included, and the copy of a closed fold
is closed too. Replacing the text drops the fold's anchors, so the editor notes the folds in
the lines it is about to move (`dmap_folds_in`), removes them (`dmap_unfold_range`), and closes
them again on their new rows, the inner ones first. Undo brings the text back but not the
folds: a fold that was moved opens.

**Many selections.** Select All Occurrences (Selection menu, editor's context menu) puts a
selection on every occurrence of the primary selection's text. With only a cursor it takes the
word under it and matches it as a whole word, so `foo` does not select inside `foobar`. Select
All Matches does the same with the find bar's matches, with its case, word and regex options.
Both stop at 10,000 selections and say so. A column selection is one selection per display row,
between two columns. Rows that end before the left column are left out, unless the rectangle
has no width, in which case every row gets a cursor. The columns count tab stops and wide
characters as the screen shows them, and a tab is one step. With the keyboard the rectangle
grows from the primary cursor and may go past the end of short rows; with the mouse, Alt+click
adds a cursor and dragging from there turns it into a rectangle. `editor_select_all_occurrences`,
`editor_find_select_all`, `editor_select_columns` and `editor_extend_columns`.

**Transforms** (Edit > Transform, and the editor's context menu for the first two): UPPERCASE,
lowercase, Title Case, snake_case, camelCase, kebab-case. Each works on every selection, or on
the word at a cursor, as one undo step. Case mapping covers ASCII, Latin-1, Latin Extended-A,
Greek and Cyrillic; combining accents stay on their letter. For the identifier cases, words are
split at `_`, `-` and blanks, where a small letter or a digit meets a capital (`fooBar`), and
before the last capital of a run followed by a small letter (`HTTPServer` is `http_server`).
Blanks between words join them, as in Zed: `Hello World` becomes `hello_world`. Leading and
trailing underscores stay. Edit > Lines also has Sort Lines, Sort Lines Ignoring Case, Reverse
Lines, Remove Duplicate Lines (the first stays, in place) and Trim Trailing Whitespace (the
selected lines, or every line when nothing is selected). Sorting is stable, and the sorted
lines end up selected. The string functions are in `src/editor/transform.c`, so they are tested
without an editor.

**On save**, `remove_trailing_whitespace_on_save` and `ensure_final_newline_on_save` (both off
by default) trim every line and add a final line break, before format on save. The change goes
through an editor showing the file, so undo takes it back. In Markdown, two or more spaces at
the end of a line after text stay, since they are a line break there.

**Toggle comment** works on the lines of every selection, as one undo step. If every line
that is not blank already starts with the language's line comment, the markers are removed,
with one space after each. Otherwise a marker and a space go at the smallest indentation of
those lines, and blank lines are left alone. One decision covers all the cursors. **Toggle
block comment** wraps each selection, or a cursor's line without its indentation, in the
block markers, and unwraps text that is already wrapped. A language with only one kind uses
it for both commands (OCaml and CSS have block comments only). The language is the one at the
cursor: in a Markdown code block, the block's. The markers of the built-in languages are in
`k_comments` (`src/language/language.c`). `language.json` and extensions give them as
`"line_comment": "#"` and `"block_comment": ["/*", "*/"]`. In a list of excerpts the
command is refused.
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
- Searching copies the whole text and caps results at 200,000 matches.
- Changing the wrap width lays out the whole file again (the layout of unedited lines is not
  kept between wrap widths).
- Bracket matching and folding know nothing about syntax.
- Folds are not part of undo: undoing a line move restores the text, and a fold it carried
  opens.
- Case mapping is one code point to one code point and covers only the scripts listed above;
  there is no special casing such as German "ß" to "SS", or Turkish dotted and dotless i by
  locale.
- A column selection cannot have parts past the end of short rows: they are left out, or get
  a cursor at the row's end when the rectangle has no width.
- Selection operations are no longer kept in the buffer's operation log: only the latest set
  per replica is kept, since cursor movement is frequent and old positions are worthless.
