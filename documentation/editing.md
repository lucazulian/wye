# Editing

Everything you do to text in Wye: cursors and selections, moving around, line commands, case
changes, undo, the clipboard, find and replace in a file, and saving. Every command here is a
named action, so it can be run from the command palette (Cmd+Shift+P), bound to other keys in
`keymap.json` (see [Keymap](keymap.md)), or chosen from a menu. What you do with them can be
recorded and done again: see [Macros](macros.md).

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.
"Ctrl" is always Control.

## Using it

### Moving and selecting

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `move-left`, `move-right` | Left, Right | | One character |
| `move-up`, `move-down` | Up, Down | | One display row, keeping the column you started from |
| `move-word-left`, `move-word-right` | Alt+Left, Alt+Right | | One word |
| `move-line-start` | Cmd+Left, Home | | To the first non-blank character, then to column 0 |
| `move-line-end` | Cmd+Right, End | | To the end of the line |
| `move-page-up`, `move-page-down` | Page Up, Page Down | | One screen |
| `move-document-start`, `move-document-end` | Cmd+Up, Cmd+Down | | Start or end of the file |
| `select-left` ... `select-document-end` | the same keys with Shift | | Extend the selection by the same motion |
| `select-all` | Cmd+A | Selection > Select All | Select the whole file |
| `select-larger-syntax-node` | Alt+Up | Selection > Expand Selection | Grow the selection to the enclosing syntax node |
| `select-smaller-syntax-node` | Alt+Down | Selection > Shrink Selection | Go back to the previous, smaller selection |
| `expand-selection-to-line` | Cmd+L | Selection > Expand Selection To > Line | Select the whole line with its line break; again, the next line too |
| `expand-selection-to-brackets` | Ctrl+Shift+M (macOS only) | Selection > Expand Selection To > Brackets | Select what is between the brackets around the selection; again, the brackets too; then the next ones out |
| `expand-selection-to-indentation` | | Selection > Expand Selection To > Indentation | Select the lines around the cursor indented at least as much as its own; again, the level outside |
| `expand-selection-to-tag` | | Selection > Expand Selection To > Tag | In HTML, XML and JSX, select the content of the element around the selection; again, the element; then the content of the one outside |
| `jump-to-bracket` | Cmd+M | Go > Go to Matching Bracket | Jump to the bracket that pairs with the one at the cursor |
| `go-to-line` | Ctrl+G | Go > Go to Line… | Ask for a line number and go there |
| `go-back`, `go-forward` | see below | Go > Back, Go > Forward | Return to where you were before a jump |
| `scroll-up`, `scroll-down` | Ctrl+Up, Ctrl+Down (macOS only) | | Scroll three lines without moving the cursor |
| `cancel` | Escape | | Close what is open (menu, picker, find bar, popup), or go back to one cursor |

Go back and Go forward are Ctrl+- and Ctrl+Shift+- on macOS, Ctrl+Alt+- and Ctrl+Shift+- on
Linux. A place is remembered each time you jump: Go to File, Go to Line, Go to Symbol, Go to
Definition and similar. Up to 200 places are kept.

Mouse:

| Mouse | What it does |
| --- | --- |
| Click | Place the cursor |
| Shift+click | Extend the selection to the click |
| Double click, triple click | Select a word, a line; dragging then extends by words or lines |
| Alt+click | Add a cursor; dragging from there makes a column (rectangular) selection |
| Cmd+click | Go to the definition of what is clicked (needs a language server) |
| Click in the gutter | Select the whole line; drag to select more lines |
| Drag past the top or bottom edge | Keeps scrolling and selecting |

### Multiple cursors and selections

You can have any number of selections. Overlapping ones merge. The last one added is the
primary selection: the view follows it, and the status bar shows how many cursors there are.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `add-cursor-above`, `add-cursor-below` | Alt+Cmd+Up, Alt+Cmd+Down | Selection > Add Cursor Above / Below | Add a cursor on the row above or below |
| `select-next-occurrence` | Cmd+D | Selection > Select Next Occurrence | Select the word at the cursor, then each next occurrence of it |
| `skip-occurrence` | Cmd+K Cmd+D | Selection > Skip Occurrence | Select the next occurrence and let go of the one selected last |
| `select-all-occurrences` | Cmd+Shift+L | Selection > Select All Occurrences; editor context menu | A selection on every occurrence of the selected text. With only a cursor, the word under it, matched as a whole word |
| `find-select-all` | Alt+Enter in the find bar | | A selection on every match of the find bar, then back to the text |
| `select-column-up`, `-down`, `-left`, `-right` | Alt+Shift+Cmd+arrows | Selection > Column Selection | Grow a column selection by one row or column |

Select All Occurrences and Select All Matches stop at 10,000 selections and say so in the status
bar. A column selection is one selection per display row between two columns. Rows that end
before the left column are left out, unless the rectangle has no width, in which case every row
gets a cursor.

Escape with several cursors goes back to the primary one.

The expansions to brackets skip brackets inside strings and comments when the language has a
syntax tree, and pair only brackets of the same kind. The expansion to indentation counts a
tab as `tab_width` columns, and skips blank lines. The expansion to a tag reads the text, not
the syntax tree: `<br>` and the other void elements of HTML have no closing tag, and in JSX
and XML a tag that ends with `/>` has none either.

### Typing

- **Brackets and quotes.** Typing `(`, `[` or `{`, or a quote the language pairs, inserts the
  closing character too, when the cursor is followed by a blank, a closing bracket or the end of
  the text. Most languages pair `"` and `'`. The backtick is paired too in Markdown,
  JavaScript, TypeScript, shell, Go, Kotlin, Scala, SQL, R, Perl, Ruby, PHP, Julia and Nim.
  Haskell and F# pair `"` and the backtick but not `'`, which is part of names there. Rust,
  OCaml and the Lisps pair only `"`, and LaTeX no quote. A quote right after a letter or
  digit is not paired, so `don't` stays as typed. Typing a closer that is already there steps
  over it. Typing an opener with text selected wraps the selection. Backspace between an empty
  pair deletes both. `"auto_close_brackets": false` turns all of this off.
- **New lines** keep the indentation of the line. After `{`, `[`, `(` or `:` the new line is
  indented one level more. When the language has an indentation query, the syntax tree decides
  instead. Enter between a pair of brackets puts the closer on a line of its own; between a
  pair of quotes it does not.
- **Tab** inserts spaces up to the next indentation stop, or a tab character when `use_tabs` is
  on. With a selection over several lines, Tab and Shift+Tab indent and outdent those lines.
- **Snippets.** Completions from a language server, and the snippets you write (see
  [Snippets](snippets.md)), can have tab stops. Tab and Shift+Tab move between the stops, and
  Escape leaves the snippet. With several cursors, each stop is selected in every copy at once.

### Editing commands

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `newline` | Enter | | New line with indentation |
| `indent`, `outdent` | Tab, Shift+Tab | | Indent (or insert a tab stop), outdent |
| `delete-left`, `delete-right` | Backspace, Delete | | Delete a character, or the selection |
| `delete-word-left`, `delete-word-right` | Alt+Backspace, Alt+Delete | | Delete a word |
| `delete-line-start`, `delete-line-end` | Cmd+Backspace, Cmd+Delete | | Delete to the start or end of the line |
| `toggle-comment` | Cmd+/ | Edit > Toggle Comment; editor context menu | Comment or uncomment the lines with the language's line comment |
| `toggle-block-comment` | Alt+Cmd+/ | Edit > Toggle Block Comment | Wrap or unwrap the selection in the block comment markers |
| `move-line-up`, `move-line-down` | Ctrl+Cmd+Up, Ctrl+Cmd+Down | Edit > Lines | Move the lines of the selections |
| `duplicate-line-up`, `duplicate-line-down` | Alt+Shift+Up, Alt+Shift+Down | Edit > Lines | Copy the lines below themselves; Down puts the cursor on the lower copy |
| `delete-line` | Cmd+Shift+K | Edit > Lines > Delete Line | Delete the lines; cursors keep their column |
| `join-lines` | Ctrl+J | Edit > Lines > Join Lines | Join the selected lines, or the cursor's line with the next |
| `wrap-paragraph` | Alt+Q | Edit > Lines > Wrap Paragraph | Fill the selected lines, or the paragraph at the cursor, up to `paragraph_width` columns (see below) |
| `insert-line-above`, `insert-line-below` | Cmd+Shift+Enter, Cmd+Enter | Edit > Lines | Open a new line with the same indentation |
| `sort-lines` | | Edit > Lines > Sort Lines | Sort the selected lines (stable) |
| `sort-lines-case-insensitive` | | Edit > Lines > Sort Lines, Ignoring Case | The same, ignoring case |
| `reverse-lines` | | Edit > Lines > Reverse Lines | Reverse the order of the selected lines |
| `unique-lines` | | Edit > Lines > Remove Duplicate Lines | Remove repeated lines: the first of equal lines stays, in place |
| `trim-trailing-whitespace` | | Edit > Lines > Trim Trailing Whitespace | Remove blanks at line ends: the selected lines, or every line when nothing is selected |
| `convert-to-uppercase`, `convert-to-lowercase` | Cmd+K Cmd+U, Cmd+K Cmd+L | Edit > Transform; editor context menu | Change case of the selection, or of the word at the cursor |
| `swap-case` | | Edit > Transform > sWAP cASE | Capitals become small letters and small letters capitals, in the selection or the word at the cursor |
| `convert-to-title-case`, `convert-to-snake-case`, `convert-to-camel-case`, `convert-to-kebab-case` | | Edit > Transform | Title Case, snake_case, camelCase, kebab-case |
| `transpose` | Ctrl+T (macOS only) | Edit > Transform > Transpose | Swap the characters on each side of each cursor (at the end of a line, the two before it); with two selections or more, all with text, move each text to the next selection, the last to the first |
| `toggle-fold` | Alt+Cmd+[ | View > Toggle Fold | Fold or unfold the block that starts on the cursor's line (see [Display](display.md)) |

Notes on the line commands:

- They act on every line a selection touches. A selection that ends at the very start of a
  line leaves that line out. Each command is one undo step.
- Moving does nothing at the top of the file or on the last line. A closed fold moves as one
  line, and stays closed.
- Joining turns the line break, the blanks before it and the next line's indentation into one
  space, or into nothing next to a blank line.
- Sorting, reversing and removing duplicates need at least two lines; the lines stay selected.
- Comments use the language at the cursor. In a Markdown code block that is the block's
  language. A language with only block comments (CSS, OCaml) uses them for both commands. A
  language with no comment markers says so in the status bar.
- Case changes cover ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic, one character to one
  character. For the identifier cases, words are split at `_`, `-`, blanks, and where a small
  letter or digit meets a capital (`HTTPServer` becomes `http_server`).
- Transpose swaps whole characters, so an accented letter or an emoji moves as one. It does
  nothing on an empty line or at the start of the file, and with selections where some are
  empty and some are not.
- Wrap Paragraph works on paragraphs: lines with text, between blank lines. It keeps what
  starts each line: the indentation, the line comment of the language at the cursor (`//`,
  `#`, `--`...), the `*` of a block comment that starts with `/*`, and the `>` of a Markdown
  quote. A list item (`-`, `*`, `+`, `1.`, `1)`) starts a paragraph of its own, and the lines
  after its first are indented under its text. The width is counted in columns: a wide
  character counts two, a tab up to the next stop. A word longer than the width stays whole
  on a line of its own. `max_line_length` in `.editorconfig` wins over `paragraph_width`. The
  whole wrap is one undo step, and the cursors end at the end of each paragraph.
- In a tab of excerpts (search results, references) the line and comment commands and Wrap
  Paragraph are refused, because the lines come from different files. Open the file first.

### Undo and redo

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `undo` | Cmd+Z | Edit > Undo | Undo the last step |
| `redo` | Cmd+Shift+Z | Edit > Redo | Redo it |
| `soft-undo` | Cmd+U | Edit > Soft Undo | Undo the last step, where a move of the selections is a step as well as an edit |
| `soft-redo` | Cmd+Shift+U | Edit > Soft Redo | Redo what Soft Undo took back |

- Typing within one second of the previous keystroke, without moving the cursor in between, is
  one undo step. Each command is one step.
- Undo and redo restore the selections you had at that step.
- Several views of the same file (splits) share one undo history.
- Undo only takes back your own edits. When you edit a file together with other people (see
  [Collaboration](collaboration.md)), their edits stay. As a guest with read-only access, undo is
  refused.
- In a tab of excerpts, undo takes back the last change there in every file it touched.
- Soft undo first puts the selections back where they were, one move at a time, and undoes an
  edit only when it reaches it. Each move is a step; the last 512 steps are kept per tab. An edit made after a soft undo forgets what Soft Redo
  could bring back, as with redo. Undo and redo themselves still skip the moves.
- The undo history of a file in the project is kept when it is closed or Wye quits (see
  [Local history](local-history.md)); that of an untitled tab is not.

### Clipboard

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `copy` | Cmd+C | Edit > Copy; editor context menu | Copy the selections, one per line. With no text selected, the whole line of each cursor |
| `cut` | Cmd+X | Edit > Cut; editor context menu | The same, and delete what was copied |
| `paste` | Cmd+V | Edit > Paste; editor context menu | Paste at every cursor. In the agent's message field, a picture on the clipboard with no text is attached to the message instead (see [AI agent](ai-agent.md)) |

When you paste as many lines as there are cursors, each cursor gets one line. Pasted line
endings become `\n`, and text that is not valid UTF-8 is repaired.

### Find and replace in a file

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `find` | Cmd+F | Edit > Find | Open the find bar |
| `replace` | Alt+Cmd+F | Edit > Replace | Open the find bar on the replace field |
| `find-next`, `find-previous` | Cmd+G, Cmd+Shift+G | Edit > Find Next / Find Previous | Select the next or previous match, wrapping around |

In the find bar:

| Action | Key | What it does |
| --- | --- | --- |
| `find-confirm` | Enter | Next match; in the replace field, replace this match and go to the next |
| `find-previous` | Shift+Enter | Previous match |
| `replace-all` | Cmd+Enter | Replace every match, as one undo step |
| `find-select-all` | Alt+Enter | A cursor on every match, back to the text |
| `find-switch-field` | Tab | Switch between the find and replace fields |
| `find-toggle-case` | Alt+Cmd+C | Match case |
| `find-toggle-word` | Alt+Cmd+W | Whole word |
| `find-toggle-regex` | Alt+Cmd+R | Regular expression |
| `cancel` | Escape | Close the find bar |

- The three options are also buttons inside the search field, at its right end: `Aa` (match
  case), `W` (whole word) and `.*` (regular expression). One that is on is lit; a click turns it on or off.
- Selected text of one line (under 200 bytes) fills the find field when the bar opens.
- With the keyboard in the Agent panel, `find` searches the thread's conversation instead of
  the file: see [AI agent](ai-agent.md#finding-text-in-the-conversation).
- Matches update while you type, and when the text changes. Up to 200,000 matches are found.
- Without "match case", letters match in either case, in every script: Unicode's simple case
  folding, so `Σ`, `σ` and `ς` find each other, and so do `K` and the Kelvin sign. A letter
  that folds to several (`ß` to `ss`) is matched only by itself.
- "Whole word" requires no letter, digit, `_` or non-ASCII character just before and after.

**Regular expressions** (Wye's own engine, which never backtracks, so no pattern can hang):

| Syntax | Meaning |
| --- | --- |
| `.` | Any character except a line break |
| `[a-z]`, `[^...]` | Character classes |
| `\d \w \s`, `\D \W \S` | Digit, word character, blank, and their opposites (ASCII only) |
| `\b`, `\B` | Word boundary, not a boundary |
| `\n \t \r \f \v`, `\.` | Escapes, and escaped punctuation |
| `^`, `$` | Start and end of a line (always per line) |
| `( )`, `(?: )` | Group, group without capture |
| `a\|b` | Alternation |
| `* + ?`, `{n}`, `{n,}`, `{n,m}` | Repetition; add `?` for the lazy form |

In the replacement, `$0` is the whole match, `$1` to `$9` are the groups, and `$$` is a dollar
sign. A pattern that does not compile shows its error in the find bar.

To search every file of the project, see [Search](search.md).

### Saving

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `save` | Cmd+S | File > Save | Save the file. An untitled file asks for a name |
| `save-as` | Cmd+Shift+S | File > Save As… | Save under another path, relative to the project or absolute |
| `save-all` | Alt+Cmd+S | File > Save All | Save every changed file that needs no question |
| `reopen-with-encoding` | | File > Reopen with Encoding…; the encoding in the status bar | Read the file's bytes again as another encoding (see [Encodings](encodings.md)) |
| `save-with-encoding` | | File > Save with Encoding… | Save the file in another encoding, which it keeps |
| `new-file` | Cmd+N | File > New File | A new untitled tab |

- A dot on a tab marks unsaved changes; with `"autosave"` files are also saved by themselves
  (see below).
- Saving writes a temporary file next to the original and renames it over, keeping the file's
  permissions and group, line endings (LF or CRLF), encoding and byte order mark. A new file
  gets the permissions the process's umask leaves. When the write fails at any step (disk full,
  no permission, a permission that cannot be kept), the original file is left as it was, the
  temporary file is removed, and the status bar says `cannot save: REASON`; the tab keeps its
  unsaved changes.
- A symbolic link is followed: the file it names is written (made, when it does not exist yet)
  and the link stays a link, also through a chain of links. A link to a folder, or links that
  make a loop, fail the save.
- A file with other names (hard links), or owned by another user, is written into rather than
  replaced, so that every name sees the new text and the file keeps its owner, group and
  extended attributes. Its old bytes are first copied to a private file beside it
  (`NAME.wye-` and 12 digits); when the write fails, they are written back and the copy is
  removed. Only when writing them back fails too does the copy stay, with the old text.
- The same is done for a file whose group cannot be given to a new file (a group you are not
  in), and for a file in a folder that takes no new file (one you may not write in, while the
  file itself is yours to write). In such a folder there is no copy beside the file: the old
  bytes are held in memory until the write is over, and written back if it fails.
- A file that is not UTF-8 is written in the encoding it was read in. When that encoding has
  no byte for a character of the text, the save is refused and the status bar says which
  character and where; see [Encodings](encodings.md).
- A file that does not exist opens empty and is created by the first save.
- Save As uses the new name's [EditorConfig](editorconfig.md) rules for the encoding and
  line endings on the first write. If the write fails, the tab keeps its original name,
  encoding, line endings and unsaved changes.
- Save As to a file that exists asks first: `NAME exists: replace it?`, Replace or Cancel.
  When that file changes on disk while the question is open, it is asked again. Save As to a
  file open in any project window, or to a folder, is refused (`... is already open`,
  `... is a folder`). Wye checks again for an open file when you choose Replace.
  Save As to the file's own name is Save.
- A question about a save stays with the file it asked about: answering it after choosing
  another tab saves that file, and closing the file's last tab meanwhile drops the question.
- Images, PDFs, workbooks (`.xlsx`, `.ods`...) and binary STL models are only shown: Save, Save
  As and Save All never write them (the status bar says `images cannot be edited` for an image
  or a PDF, `spreadsheets cannot be edited`, `binary STL files cannot be edited`). A CSV file or a text STL model is text and saves as
  such. A file still being read in the background cannot be saved until it is in. The hex
  editor writes the file it shows with Save, and has no Save As.
- Saving `settings.json`, `keymap.json` or a theme in the configuration folder applies it at once.
- Closing the last tab of a file with unsaved changes asks: save, discard, or cancel.
- Quitting and opening another folder ask nothing: the unsaved changes, and the untitled
  tabs, are kept and come back at the next start (see [Hot exit](hot-exit.md)). With
  `"hot_exit": false`, or where no session is restored, they ask about all files instead:
  save all, leave without saving, or cancel.

**On save**, in this order:

1. `remove_trailing_whitespace_on_save` trims the end of every line. In Markdown, two or more
   spaces after text stay, because they are a line break there.
2. `ensure_final_newline_on_save` adds a line break at the end if there is none.
3. `format_on_save` asks the language server to format the file, then writes it (see
   [Language servers](language-servers.md)). While the answer is awaited (at most 2 seconds;
   after that the file is written as it is and a late answer is ignored), nothing is written:
   when the file changed on disk meanwhile, the write is refused and the status bar says
   `not saved: NAME changed on disk since it was read; Save asks what to do`. A file deleted
   meanwhile is written again. Save As, or closing the tab with Save, replaces the waiting
   save.

These changes are edits like any other, so undo takes them back. The `.editorconfig` files
above a file can turn the first two on or off for it, and set its line endings and encoding (see
[EditorConfig](editorconfig.md)).

**Autosave.** `"autosave"` saves files without being asked:

| Value | When a file is saved |
| --- | --- |
| `"off"` | Never (the default) |
| `"on_focus_change"` | When its tab stops being the one being typed in: another tab is chosen, or the keyboard goes to a panel, a terminal or another window |
| `"on_window_change"` | Every changed file, when the window loses the keyboard to another program |
| `{"after_delay": {"milliseconds": 1000}}` | Once nothing was typed in it for that long (50 to 600000 ms; `"after_delay"` alone is 1000) |

Save All leaves untitled files and files changed on disk alone. The count in the status bar
(`saved 3 files, 1 need attention`) includes those files and any that Wye could not encode
or write. The other files are still saved.

Autosave writes the text as it is: it does not format the file or apply
`remove_trailing_whitespace_on_save` and `ensure_final_newline_on_save`, which would move the
text under the cursor while you type; Cmd+S still does all three. It saves only what can be
saved without a question: a file that has a name, is loaded, and did not change on disk since
it was read. An untitled file, a file changed on disk (yellow tab), a file of another Wye
(collaboration) and a read-only large file wait for an explicit save. The status bar says
nothing about it.

### Files changed on disk

Open files are checked about once a second, and at once when the project folder reports a
change.

- A file with no unsaved changes follows the disk: it is reloaded by itself. The reload is one
  edit, so undo brings the old text back.
- A file with unsaved changes is not touched. Its tab turns yellow and the status bar says the
  file changed. The next save asks: overwrite the file on disk, reload it and discard your
  changes (undo brings them back), or cancel. Nothing is overwritten without that question.
- A file deleted on disk turns its tab yellow. Saving writes it again.
- A change on disk is seen by the file's size and modification time: a change that keeps both
  (the same size, written within the clock's granularity) is not seen.

## Settings

The editing part of `settings.json` (see [Settings](settings.md) for the file itself). Each key
can also be set per language under `"languages"`, see [Languages](languages.md).

```jsonc
{
    "tab_width": 4,                             // columns of a tab stop, 1..16; default: 4
    "indent_width": 4,                          // spaces per indentation level, 1..16; default: 4
    "use_tabs": false,                          // indent with tab characters; default: false
    "remove_trailing_whitespace_on_save": false, // default: false
    "ensure_final_newline_on_save": false,       // default: false
    "format_on_save": false,                    // needs a language server; default: false
    // "off" (default), "on_focus_change", "on_window_change", "after_delay" (1000 ms), or
    // { "after_delay": { "milliseconds": 50..600000 } }
    "autosave": "off",
    "editorconfig": true,       // .editorconfig rules win over these; default: true
    // Typing (, [, { or a quote the language pairs writes its closer; default: true
    "auto_close_brackets": true,
    "paragraph_width": 80,      // the column Wrap Paragraph fills to, 10..1000; default: 80
    "auto_close_tags": true,    // HTML, XML, JSX: '>' writes the closing tag; default: true
    "linked_edits": true,       // a tag renamed renames its pair; default: true
    "emmet": { "expand_with_tab": true }, // Tab expands Emmet abbreviations; default: true
    "languages": {
        // Per language; wins over the values above.
        // Keys: tab_width (1..16), indent_width (1..16), use_tabs, format_on_save.
        "go": { "use_tabs": true, "format_on_save": true },
    },
}
```

Built-in languages already have their own conventions. For example Python and Rust indent by
4 spaces, JavaScript, YAML and Ruby by 2, Go uses tabs, and Makefiles use tabs 8 columns wide.
An `.editorconfig` file in the project wins over both: see [EditorConfig](editorconfig.md).
Closing and renaming HTML tags and Emmet are in [HTML tags and Emmet](html-tags-and-emmet.md).

## Limits

- Which quotes a language pairs is a table in Wye, not a setting, and `auto_close_brackets`
  turns pairing off in every language at once: it cannot be set for one language.
- Soft undo keeps its steps in the tab: another view of the same file has steps of its own,
  and they are not kept when the tab closes.
- Folds are not part of undo: undoing a line move restores the text, and a fold it carried opens.
- Case mapping is one character to one character: no "ß" to "SS", no Turkish dotted i.
- Saving renames a new file over the old one, except for a file that is written into (see
  Saving): the extended attributes and ACLs of a file of your own with one name are not copied,
  only its permissions and its group.
- A file written into (hard links, another owner, a group that cannot be given, a folder that
  takes no new file) can be seen half written by another program while the save runs, and a
  power loss in the middle leaves it half written, with the copy of its old bytes beside it.
  When writing the old bytes back fails, the status bar says why the save failed but not that
  the copy was left. In a folder that takes no new file there is no copy: a power loss, or a
  write back that fails, leaves the file half written and the old text only in the tab's undo.
- A new file cannot be made in a folder you may not write in: only a file that is there is
  written.
- Keeping the group, and writing into a file whose group cannot be given, are tested where the
  user running the tests is in more than one group; the refusal itself is made by the tests,
  not by the system.
- Writing into a file of another owner is checked by hand only: the tests make files with hard
  links, which take the same path, since a test cannot make a file of another user without
  being root.
- Autosave is checked by application tests with the test's clock (after a delay, on another tab
  chosen, on the window losing the keyboard as a test says it does); the window really losing
  the focus to another program was tried by hand only.
- Case-insensitive search uses simple case folding, one character to one: `ß` does not find
  `ss`, and there is no Turkish dotless i. `\w`, `\d` and `\b` in a regular expression are
  ASCII only.
- On Linux, where Cmd is Control, a few default keys fall on the same key and the first binding
  wins. For example Ctrl+G is Go to Line (so Find Next has no key there) and Ctrl+Up goes to the
  start of the file (so Move Line Up has no key). Bind them in `keymap.json` if you use them.
