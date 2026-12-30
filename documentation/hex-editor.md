# Hex editor

The hex editor shows a file's bytes and changes them one at a time. Each row holds 16 bytes (a
setting): its offset in hexadecimal, the bytes as two hexadecimal digits each, in two groups of
eight, and the same bytes as characters, where a byte that is not printable ASCII shows as a
dot. It opens in a tab of its own, named after the file with "(hex)", beside any text tab of the
same file.

![The bytes of a PNG file in the hex editor: offsets, hexadecimal digits and characters](screenshots/hex-editor.png)

## Using it

File > Open in Hex Editor opens the active tab's file, or the file selected in the file tree
(also in the tree's and the tab's context menus).

The cursor is on a byte, in one of two columns: the digits (at first) or the characters. Tab
goes from one to the other; a click on a byte puts the cursor there, in the column clicked.
In the digits, typing a hexadecimal digit (0-9, a-f, A-F) changes the first half of the byte,
the next one its second half, and the cursor moves to the next byte. In the characters,
typing a printable ASCII character makes it the byte. Other characters change nothing, and
the status bar says what can be typed. Bytes are overwritten, never added or removed: the file
keeps its size.

| Action | Default key | What it does |
| --- | --- | --- |
| `open-in-hex-editor` | | Opens the file in the hex editor, or goes to its hex tab |
| `hex-left`, `hex-right` | Left, Right | One byte back or on |
| `hex-up`, `hex-down` | Up, Down | One row up or down |
| `hex-page-up`, `hex-page-down` | Page Up, Page Down | A screen up or down |
| `hex-row-start`, `hex-row-end` | Home, End, Cmd+Left, Cmd+Right | The first or last byte of the row |
| `hex-file-start`, `hex-file-end` | Cmd+Up, Cmd+Down | The first or last byte of the file |
| `hex-switch-column` | Tab | The digits or the characters |
| `hex-go-to-offset` | Ctrl+G | Asks for an offset, and goes there |
| `undo`, `redo` | Cmd+Z, Cmd+Shift+Z | Takes back the last change of a byte, or brings it back |
| `save` | Cmd+S | Writes the bytes to the file |

These keys are those of the `hex` context of the keymap (see [Keymap](keymap.md)). Go > Go to
Line… asks for an offset too in a hex tab. An offset is written in decimal (`4096`), or in
hexadecimal after `0x` (`0x1000`) or before `h` (`1000h`). One past the end goes to the last
byte. The status bar shows the cursor's offset and its byte; clicking it asks for an offset.
The context menu of the bytes has Undo, Redo, Go to Offset…, Switch Column and Save.

Undo goes back one byte at a time. The two digits typed in one byte are one change.
Opening another file leaves the hex tab open with its edits and undo history. A hex tab
with changes has the mark of unsaved changes on its tab and is asked about when it closes,
when its window closes and when Wye quits, like a text file. [Hot exit](hot-exit.md) does not
keep it: its changes are saved or lost when the window closes.

Saving writes every byte to a temporary file next to the file, then renames it over the file.
When the file changed on disk since the hex editor read it, saving asks first whether to
overwrite it. A text tab of the same file follows the file saved, as it follows any change on
disk when it has no changes of its own. A text tab with unsaved changes is not seen by the hex
editor, which shows the file as it is on disk (the status bar says so when it opens).

## Settings

```jsonc
{
    "hex_editor": {
        "bytes_per_row": 16             // 4 to 64; default: 16
    }
}
```

## Limits

- A file of more than 256 MB is not opened: the whole file is read into memory.
- Bytes cannot be inserted or deleted, only changed; there is no selection, no copy and paste,
  no search and no comparison of two files.
- The characters column shows ASCII only: other encodings, UTF-8 included, are dots.
- A hex tab does not follow the file as it changes on disk while it is open: what it shows
  is the file as it was read, until it is saved (which asks) or opened again.
- Hex tabs are not restored with the session.
- Large files are not drawn faster than others: each frame draws the rows on screen only, but
  the file is copied whole when it opens.
- The drawing is checked in screenshots with the Metal renderer, not with OpenGL.
