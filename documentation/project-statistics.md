# Project statistics

The Statistics tab tells what the files of the project, or of one of its folders, are made of:
how many files and folders there are, what they weigh, which languages they are written in, how
many of their lines are code, comments and blank, which folders hold the most lines and which
files are the longest.

![Project Statistics on Wye's sources: lines of code, files, size, languages, folders and the longest files](screenshots/project-statistics.png)

The page has, from the top:

- The folder counted, as a path: each part is a way back up to that folder.
- Four tiles: lines of code (out of all lines), files (and folders), size (and how much of it
  is binary), languages (and the one most of the code is in).
- Languages: one bar split by lines of code, then a row per language with its lines of code,
  its share and its files. The first eight are shown; the row below them shows the others.
  Kinds of file that Wye does not know are listed by their extension (`.xyz`), or as `Other`
  for files without one, in a dimmer color.
- Lines: one bar split into code, comments and blank lines.
- Folders: the folders just under the one counted, by lines, each with its share. A click
  counts that folder. `Files here` are the files directly in the folder counted.
- Longest files: the ten files with the most lines. A click opens the file.

Counting reads every file once, on a background thread, from a listing of its own. The tab says
how far it is while it counts, and how long the last count took.

## Opening it

| Where | What |
| --- | --- |
| View > Project Statistics, the palette (`project-statistics`) | The whole project. The tab is brought forward if it is open (one per window) |
| Folder Statistics in the file tree's context menu (`folder-statistics`) | The folder chosen in the tree; on a file, its folder; below the last row, the whole project |
| `folder-statistics` from the palette, with an editor in front | The folder of the active file |

## In the tab

| Key or click | Action | What it does |
| --- | --- | --- |
| A folder in Folders | | Counts that folder |
| A file in Longest files | | Opens it |
| A part of the path at the top | | Counts that folder again |
| `backspace`, `cmd-up` | `statistics-up` | Counts the folder above |
| `cmd-r`, Refresh | `statistics-refresh` | Counts again, after files changed on disk |
| Include ignored files | `statistics-toggle-ignored` | Counts what `.gitignore` hides too, or leaves it out again |
| `up`, `down` | `statistics-scroll-up`, `statistics-scroll-down` | Scrolls a little |
| `pageup`, `pagedown` | `statistics-page-up`, `statistics-page-down` | Scrolls a page |
| `home`, `end` | `statistics-top`, `statistics-bottom` | Scrolls to an end |

The tab's context menu has Refresh, Include Ignored Files and Up One Folder. The keys are in the
`statistics` context of the [keymap](keymap.md).

## What is counted

The files are those the file tree lists: what `file_scan_exclusions` leaves out is never
counted, and what `.gitignore` hides is left out unless Include ignored files is on (then
`file_scan_inclusions` is replaced by a rule that brings everything back). Folders added to
the project are counted with it, under their names.

A language is known by the file's name (`Makefile`, `CMakeLists.txt`, `Dockerfile`...) or its
extension, case ignored, from a table of about 70 languages and formats in
`src/workspace/code_stats.c`. Its comment markers come from the same table.

- A line is **blank** when it has nothing but spaces, tabs or a carriage return.
- A line is a **comment** when everything on it is inside comments: a line comment (`//`,
  `#`, `--`...), or a block comment (`/* */`, `<!-- -->`, `{- -}`...), which may span lines.
  In languages whose blocks nest (Rust, Swift, Kotlin, Haskell, OCaml...) they are counted as
  nested.
- A line is **code** when anything on it is not inside a comment. A comment after code is a
  line of code.
- In a file Wye does not know, every line that is not blank is code.

A comment marker inside a string is not a marker: strings are followed with their quotes and
backslash escapes. A file with a NUL byte in its first 8 KB is binary: it counts as a file and
by its size, and has no lines. So does a file larger than 64 MB.

## Limits

- Comments are found with markers and strings, not with the language's grammar. A string
  follows its quotes on one line only, so a string that spans lines (Python's `"""`, Go's raw
  strings, C++ raw strings) may make a marker inside it count. Python docstrings count as code.
  Ruby's `=begin` blocks, Perl's POD and nested comments in languages the table does not mark
  as nesting are not recognised.
- `.scm` files count as Lisp, including tree-sitter queries.
- Generated and vendored code is counted like any other unless `.gitignore` hides it; there is
  no list of generated files as GitHub's Linguist has.
- The counts are of the files on disk when the count ran. They do not follow later changes;
  Refresh counts again. Unsaved changes in open tabs are not counted.
- Not available with no project open, or as a guest of a shared project (the files are the
  host's).
- A project with more entries than a scan lists (400,000) is counted in part, and the tab says
  so.
- The counting is covered by unit tests (`tests/test_code_stats.c`), property tests
  (`code_stats_prop_` in `tests/test_properties.c`) and the fuzz target `fuzz_code_stats`,
  which feeds it any bytes.
- What the tab draws is covered by application tests (`tests/app/statistics/`) through the
  `statistics` query and the `statistics-...` targets, and was looked at in screenshots on
  macOS with both renderers, Metal and OpenGL. The drawing code in `src/app/stats_view.c` has
  no unit tests and no mutation run: no headless test reaches it.
