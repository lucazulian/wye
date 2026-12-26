# Compare

Compare shows the difference between two files as a diff, in a tab of its own. The two files
can be anywhere: in the project or outside it, tracked by git or not. A file can also be
compared with its saved version, with the text on the clipboard, or with a revision of the
[local history](local-history.md).

![A file compared with its saved version, split: the old text at the left, the new at the right](screenshots/compare.png)

The diff has two layouts. **Unified** puts the removed lines above the added ones, in one
column. **Split** puts the old file at the left and the new one at the right, with blank rows
where one side has fewer lines, so that the two sides line up. In both, the words that changed
inside a line are marked, and unchanged lines far from a change fold into a row that opens on a
click.

The new side is the file itself: you can type in it, save it, and the diff follows your edits.
The old side is shown, never changed. To compare changes tracked by git, see [Review](review.md).

In the tables below, Cmd is Command on macOS and Control on Linux.

## Using it

### Opening a comparison

| How | Old side (left) | New side (right) |
| --- | --- | --- |
| File > Compare > Compare Files… (`compare-files`) | The first file asked for | The second file asked for |
| File > Compare > Compare Active File with… (`compare-with-file`), or the tab's menu: Compare with… | The file asked for | The active file |
| File > Compare > Compare with Saved (`compare-with-saved`), or the tab's menu | The file on disk | The active file, with its unsaved changes |
| File > Compare > Compare with Clipboard (`compare-with-clipboard`), or the tab's menu | The text on the clipboard | The active file |
| Select for Compare (`compare-select`), then Compare with Selected (`compare-with-selected`), in the file tree's or the tab's menu | The file selected first | The active file, or the file selected in the tree |
| The file tree's menu: Compare Selected Files (`compare-selected-files`), with two files selected (Cmd+click) | The first of the two, in the tree's order | The second |
| File > Local History > Show Local History…, a revision, then Compare with the current text | The revision | The file as it is now |
| The action `compare-files:OLD|NEW` | `OLD` | `NEW` |
| `wye --diff OLD NEW` on the command line | `OLD` | `NEW` |

The files asked for are picked from the project's files. A path that starts with `/` or `~/`
can also be typed, for a file outside the project. Relative paths in `compare-files:OLD|NEW`
are relative to the project's folder. A path there may not contain `|`.

Each comparison opens a new tab, named `OLD ↔ NEW` after the two files. Several can be open at
once.

`wye --diff OLD NEW` opens a window on the folder of `NEW` (as `wye NEW` would) with the
comparison in it, without restoring the session. Paths are relative to the working folder. It
can serve as git's diff tool:

```sh
git difftool -y -x 'wye --diff'
```

`git difftool` waits for Wye to quit before it shows the next file.

### The bar

The first row of the bar shows the two files, the old one in red and the new one in green, and
the lines added and removed, as `+N -M`. Split, each name is above its column.

The second row has:

| Button | What it does |
| --- | --- |
| Unified, Split | Changes the layout |
| Ignore Whitespace | Lines that differ only in blanks (spaces, tabs, a `\r`) count as the same, as with `git diff -w` |
| Swap | Swaps the two sides |
| N changes | How many changes there are |
| Previous, Next | Goes to the previous or next change (shown when the bar is wide enough) |

### Reading the diff

- Removed lines have a red background and their old line numbers. Added lines have a green
  background and their new line numbers. Unchanged lines are drawn as in the editor, with the
  syntax colors of the file.
- A removed line and the added line that replaced it show the words that changed, in the theme
  colors `diff_word_added` and `diff_word_removed`. Lines are paired by their place in the
  change: the first removed line with the first added line, and so on. Words are not marked when
  a line has no partner, when either line is longer than 2000 bytes or has more than 256 words,
  or when fewer than a third of the words stayed the same.
- Around each change, `compare.context` unchanged lines are shown. The others fold into a row
  "N unchanged lines", which also shows the last of the lines it hides. A click on the row shows
  all of them. A click in the arrows' column at its left shows 20 at a time: on the row above
  the first change, the 20 lines just above the change; on the row below the last change, the
  20 just below it; on a row between two changes, its upper half shows 20 lines below the change
  above, its lower half 20 above the change below.
- Show All Lines (`compare-show-all`) shows every line of the file. Choosing it again folds the
  unchanged lines again, including those opened by hand.
- When the two texts are the same, the tab says so, and so does the status bar. A binary file,
  or a file over 4 MB, is not compared; the tab says that instead.

### Moving and editing

- F7 and Shift+F7 go to the next and the previous change. At the last or first change, the
  status bar says there is none further.
- Alt+Enter (`compare-open-file`) opens the new side's file in an editor tab, at the line of the
  cursor when it is on a line of that file.
- The new side's lines are the file's own text: you can type in them, undo, and save with Cmd+S.
  If the file is not open in another tab, closing the comparison with unsaved changes in it asks
  first, as closing any tab of excerpts does.
- After an edit, the diff follows a quarter of a second later. Changes on disk and edits made in
  another tab are followed the same way.
- An edit in the old side's lines is refused, and the status bar says so. The same holds for the
  new side when it is not a file (the clipboard, a saved version or a revision is a text taken
  once).
- Split, a click in the left column gives it the keyboard: you can move in it, select its text
  and copy it. A click in the right column gives the keyboard back to the new side. The two
  columns scroll together, up and down and sideways.

### Copying the changes

Copy as Patch (`compare-copy-patch`) puts the changes on the clipboard as a unified diff, with
`compare.context` lines of context and the two names in its `---` and `+++` lines. It can be
applied with `patch` or `git apply`.

### Menus

File > Compare has every action. The context menu of a comparison has Next Change, Previous
Change; Split or Unified, Ignore Whitespace, Swap Sides, Show All Lines; Copy, Copy as Patch and
Open File.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `compare-files` | | File > Compare > Compare Files… | Asks for the old file, then the new one, and compares them |
| `compare-files:OLD|NEW` | | | Compares the two files |
| `compare-with-file` | | File > Compare > Compare Active File with…; tab menu: Compare with… | Asks for a file and compares it with the active file |
| `compare-with-saved` | | File > Compare > Compare with Saved; tab menu | The active file against its version on disk |
| `compare-with-clipboard` | | File > Compare > Compare with Clipboard; tab menu | The text on the clipboard against the active file |
| `compare-select` | | File > Compare > Select for Compare; tab and file tree menus | Remembers the active file, or the file selected in the tree, as the old side |
| `compare-with-selected` | | File > Compare > Compare with Selected; tab and file tree menus | Compares the remembered file with the active file, or with the file selected in the tree |
| `compare-selected-files` | | File tree menu: Compare Selected Files | Compares the two files selected in the tree |
| `compare-next-change`, `compare-previous-change` | F7, Shift+F7 | File > Compare; comparison menu | Next or previous change |
| `compare-toggle-layout` | | File > Compare > Split or Unified; comparison menu | Switches between the two layouts |
| `compare-toggle-whitespace` | | File > Compare > Ignore Whitespace; comparison menu | Compares with blanks ignored, or not |
| `compare-swap` | | File > Compare > Swap Sides; comparison menu | Swaps the old and the new side |
| `compare-show-all` | | File > Compare > Show All Lines; comparison menu | Shows every line, or folds the unchanged ones again |
| `compare-copy-patch` | | File > Compare > Copy as Patch; comparison menu | The changes as a unified diff, on the clipboard |
| `compare-open-file` | Alt+Enter | File > Compare > Open File; comparison menu | Opens the new side's file in an editor tab |

The keymap contexts are `compare` for a comparison tab and `compare-old` for its left column
when split. `compare-old` falls back to `compare`, `compare` to `excerpts`, then to `editor`.
See [keymap.md](keymap.md).

## Settings

```jsonc
{
    "compare": {
        "layout": "unified",        // a new comparison: "unified" or "split"; default: "unified"
        "context": 3,               // unchanged lines around a change, 0 to 20; default: 3
        "word_diff": true,          // mark the words changed inside a line; default: true
        "ignore_whitespace": false, // a new comparison ignores blanks; default: false
    },
}
```

A `context` outside 0 to 20 is clamped. An unknown `layout` keeps the previous value. The
buttons of the bar change one comparison only, not the settings.

## Limits

- Two files at a time. Folders are not compared.
- Files over 4 MB, binary files (a NUL byte in their first 8000 bytes) and images are not
  compared.
- The diff is computed again on the main thread after each edit, a quarter of a second later.
  On very large files a keystroke can be felt.
- Split, rows line up only when neither side wraps: soft wrap is off in a split comparison, and
  comes back when switching to unified. Just after an edit that adds or removes a line, the two
  columns are off by that line until the diff follows.
- The old side cannot be edited from the comparison, even when it is a file. Open it in its own
  tab to change it; the comparison follows.
- Lines are paired for the word marks by their place in a change, not by how alike they are.
- The row of unchanged lines shows the last hidden line, not the enclosing function.
- Nothing is kept between runs: comparisons are not restored with the session, and Select for
  Compare is forgotten when Wye quits.
- The ▶ run buttons, inlay hints, diagnostics and the git change marks are not shown in a
  comparison.
- The drawing (the bar, the folded rows, the blank rows of the split) is checked by the
  application tests and by screenshots, not by unit tests or mutation testing. How the rows are
  chosen (`diff_layout` in `src/text/diff.c`) has example tests, a property test and a mutation
  run.
