# Bookmarks

A bookmark marks a line of a file to come back to. It shows as a small ribbon in the accent
color between the line's number and its text, follows its line as text is typed or removed
above it, and is kept for the project: closing the file, the window or Wye does not lose it.

## Using them

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `bookmark-toggle` | F3 | Go > Bookmarks > Toggle Bookmark, and the editor's context menu | Sets a bookmark on the cursor's line, or removes the one there |
| `bookmark-next` | Alt+F3 | Go > Bookmarks > Next Bookmark | Goes to the next bookmark, in this file and then in the next files |
| `bookmark-previous` | Alt+Shift+F3 | Go > Bookmarks > Previous Bookmark | The same, backwards |
| `bookmark-list` | Cmd+F3 | Go > Bookmarks > All Bookmarks… | Lists every bookmark of the project |
| `bookmark-clear-file` | | Go > Bookmarks > Clear Bookmarks in File | Removes the bookmarks of the active file |
| `bookmark-clear-all` | | Go > Bookmarks > Clear All Bookmarks | Removes every bookmark of the project |

Next and Previous go through the bookmarks in the order of their files' paths and then of
their lines, and come round from the last to the first. A file that is not open is opened.
Going to a bookmark is a place Go Back (Ctrl+-) returns from.

The list shows each bookmark's line as it reads now (for a file that is open; else the file's
path), with the file and the line number beside it. Typing filters it; Enter goes there.

A bookmark is on a line, not on a column: it stays at the start of the line when the line is
edited, and moves with it when lines are added or removed above. When a line with a bookmark
is joined with the one above, the bookmark goes to the line they make; two bookmarks that end
on the same line become one. A file changed outside Wye while it is closed keeps its bookmarks
on the same line numbers.

## Where they are kept

In the configuration folder, under `bookmarks/`, one JSON file per project folder (named after
a hash of its path), written after each change:

```json
{"bookmarks": [{"path": "src/main.c", "line": 12}, {"path": "README.md", "line": 3}]}
```

Paths are relative to the project's folder (absolute for a file outside it), lines count from
1. The file is read when the project opens; a file that does not parse gives no bookmarks, and
entries that are not of that shape are skipped. There are no settings.

## Limits

- Bookmarks have no names or notes, and the list cannot be sorted other than by file and line.
- They are set in a file's text only: not in excerpts, previews, notebooks shown as cells, the
  hex editor or terminals.
- A file renamed or moved, in Wye or outside, loses its bookmarks (they keep the old path).
- At most 10000 bookmarks per project.
- The ribbon is checked in screenshots with the Metal renderer, not with OpenGL.
