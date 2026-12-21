# Search

Finding things across a project: search and replace in every file, results shown as an
editable list of excerpts, symbols of a file or of the whole project, the outline panel, and
the list of problems. Searching inside one file (the find bar) is described in
[Editing](editing.md#find-and-replace-in-a-file).

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.

## Using it

### Find and replace in the project

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `find-in-project` | Cmd+Shift+F | Edit > Find in Project; status bar search button | Open the Project Search tab, on the search field |
| `replace-in-project` | Cmd+Shift+H | Edit > Replace in Project | The same, on the replace field when there is already a query |
| `find-in-folder` | | File tree context menu > Find in Folder… | Open it with the files field set to that folder |

The Project Search tab has one field at its top, and two more that come and go:

| Field | Content |
| --- | --- |
| Find in project | The text or regular expression to look for. Selected text of one line fills it in |
| Replace with | The replacement. With a regular expression, `$0` to `$9` are the match and its groups, `$$` a dollar sign. Shown by **Replace**, right of the search field |
| Files | Which files to search: patterns written as in `.gitignore`, separated by commas or spaces. `!` in front leaves files out. Empty: every file. Shown by **Filters** |

**Replace** and **Filters** are lit while their row is shown. Replace in Project
(`replace-in-project`) and Find in Folder open the tab with their row shown, and Tab shows the
row it moves to. Hiding the files row empties it and searches again, so a filter that cannot be
seen never narrows the results. The replace row ends with **Replace All**, which does what
Cmd+Enter does and is dim while there is nothing to replace.

Keys while a field has the keyboard:

| Action | Key | What it does |
| --- | --- | --- |
| `project-search` | Enter | Run the search |
| `project-find-next-field`, `project-find-previous-field` | Tab, Shift+Tab, Down, Up | Move between the fields |
| `project-find-toggle-case` | Alt+Cmd+C | Match case, and search again |
| `project-find-toggle-word` | Alt+Cmd+W | Whole word, and search again |
| `project-find-toggle-regex` | Alt+Cmd+R | Regular expression, and search again |
| `project-find-toggle-replace` | | Show or hide the replace row |
| `project-find-toggle-filters` | | Show or hide the files row |
| `replace-in-results` | Cmd+Enter | Replace every match shown in the results |
| `cancel` | Escape | Leave the fields for the results |

Inside the search field, at its right end, are the three options as buttons (`Aa` match case,
`W` whole word, `.*` regular expression; one that is on is lit, and a click turns it on or
off). Right of the field Wye shows the number of matches and files (`...` while searching,
`(more)` when results were cut off). With the replace row hidden, Cmd+Enter shows it and
replaces nothing: a replacement is never made from a field that is not on screen. A regular expression that does not compile shows its error there. The options and the regular expression syntax are the same as in the
find bar; see [Editing](editing.md#find-and-replace-in-a-file).

Examples for the files field:

| Files | Searches |
| --- | --- |
| `src` | Everything under the folder `src` |
| `*.c, *.h` | C sources and headers anywhere |
| `src, !*.test.js` | Everything under `src` except test files |
| `!third_party` | Everything except `third_party` |

A pattern matches a file when it names the file or any folder above it.

What is searched: the files of the project, including folders added to it, without the files
`.gitignore` hides (see [Projects and files](projects-and-files.md)). A file that is open is
searched as it is in the editor, unsaved changes included. Files that are not UTF-8 are read
as a tab reads them (see [Encodings](encodings.md)). Files over 8 MB and binary files (a zero
byte near the start of a file that is not UTF-16) are skipped.

### Results as excerpts

The results are a tab of excerpts: each match with two lines around it, matches close together
sharing one excerpt, under a header naming the file. It works like a text tab:

- **Edit in place.** Type, use multiple cursors, find and replace in it. Each edit goes to the
  file it came from. An edit has to stay inside one excerpt; one that spans two is refused.
- **Save** with Cmd+S: every file changed through the excerpts is saved. Files that also changed
  on disk are skipped and counted as needing attention.
- **Undo** takes back the last change in every file it touched.
- **Replace all** (Cmd+Enter in the fields) replaces every match shown, as one undo step. Nothing
  is written to disk until you save. It waits until the search has finished.
- Closing the tab while files changed through it have no other tab asks: save all and close,
  discard the changes, or cancel.
- Line commands (move, duplicate, delete, join lines, comments, sorting) are refused, because
  neighbouring lines come from different files.

Each file's excerpts are under a header: a triangle, the file's icon, its folders dimmed and its
name, with `*` when it has unsaved changes. A click on the header folds the file's excerpts
away, and another shows them again. Under the pointer the header has an **Open** button, which
opens the file at its first excerpt.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `open-excerpt` | Alt+Enter | Editor context menu > Open File at This Line | Open the file at the place of the cursor |
| `expand-excerpt` | Shift+Enter | | Show five more lines around the cursor |

The same kind of tab shows references (Shift+F12), problems (Cmd+Shift+M) and changes a
language server made over several files.

### Go to symbol

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `go-to-symbol` | Cmd+Shift+O | Go > Go to Symbol in Editor… | Pick a symbol of the file by a fuzzy name ([how names are matched](projects-and-files.md#how-names-are-matched)) |
| `go-to-project-symbol` | Cmd+T | Go > Go to Symbol in Project… | Pick a symbol of the whole project, as the language server finds it |
| `language-server-symbols` | | | The file's symbols as the language server lists them |

- **In the file**, symbols come from the language's outline query (see
  [Languages](languages.md)), in the order of the file, indented by nesting, with their line
  numbers. For a file whose language has no grammar, the language server's list is used.
- **In the project**, the language server is asked as you type, up to 200 results, each with
  its file and line. A file of that language must be open with its server ready.
- Each jump is remembered, so Go > Back (`go-back`) returns.

### Outline panel

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `outline-panel` | Cmd+Shift+B | View > Outline Panel | Show the panel and move the keyboard there, or back |
| `outline-previous`, `outline-next` | Up, Down (in the panel) | | Move to the previous or next symbol; the cursor follows |
| `outline-open` | Enter (in the panel) | | Go to the symbol and back to the text |
| `outline-erase` | Backspace (in the panel) | | Delete the last character of the filter |
| `outline-escape` | Escape (in the panel) | | Clear the filter; pressed again, back to the text |

The panel lists the symbols of the file in the active tab, indented by nesting, with line
numbers. Typing filters them by a fuzzy match. The selection follows the cursor, and a bar marks
the symbol the cursor is in. A click goes to a symbol; a double click also returns to the text.
Its place in the window is `"outline"` in `panel_positions` (see [Display](display.md)).

The same symbols feed the breadcrumbs and the sticky lines, described in
[Display](display.md).

### Problems

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `problems` | Cmd+Shift+M | View > Problems; status bar problem counts | Open the errors and warnings of the project as excerpts, each message at the end of its line |
| `next-problem`, `previous-problem` | F8, Shift+F8 | Go > Next Problem, Previous Problem | Move to the next or previous problem of this file, wrapping around |

Problems come from language servers (see [Language servers](language-servers.md)); hints and
information messages are left out of the list. The status bar shows the counts of errors and
warnings, and the problem at the cursor; a click on it goes to the next one.

## Limits

- Project search stops at 10,000 matches or 2,000 files and says `(more)`.
- Only files up to 8 MB are searched. With `"fallback_encoding": "utf-8"`, files that are not
  valid UTF-8 are skipped.
- The search runs when you press Enter or change an option, not while you type.
- Excerpts are not restored with the session.
- A file's excerpts are folded with the mouse only, and a new search shows them all again.
- The header with its triangle and Open is drawn in the tabs of search results, references and
  problems; a review and an agent's changes keep headers of their own.
- An edit across two excerpts is refused rather than split.
- The outline, breadcrumbs and sticky lines come from the outline query only, not from a
  language server.
- Go to Symbol in Project and Problems need a running language server.
