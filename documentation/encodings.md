# Encodings

Wye holds text as UTF-8, and reads and writes files in other encodings too. A file that is
Latin-1, Windows 1252 or UTF-16 opens as the text it is, and a save writes it back in the
encoding it came in: no byte is replaced on the way in, and no character on the way out.

| Name | In the lists | What it is |
| --- | --- | --- |
| `utf-8` | UTF-8 | The default. `utf-8-bom` when writing: with a byte order mark |
| `utf-16le` | UTF-16 LE | Two bytes a unit, the low byte first. `utf-16le-bom`: with a mark |
| `utf-16be` | UTF-16 BE | Two bytes a unit, the high byte first. `utf-16be-bom`: with a mark |
| `iso-8859-1` | Western (ISO 8859-1) | Latin-1 |
| `iso-8859-2` | Central European (ISO 8859-2) | Latin-2 |
| `iso-8859-15` | Western (ISO 8859-15) | Latin-9: Latin-1 with the euro sign |
| `windows-1250` | Central European (Windows 1250) | |
| `windows-1251` | Cyrillic (Windows 1251) | |
| `windows-1252` | Western (Windows 1252) | What most files that are "Latin-1" really are |
| `mac-roman` | Western (Mac Roman) | Files of the classic Mac OS |

A name is not case sensitive, and a few others in common use are understood: `utf8`, `utf-16`
(little endian), `latin1`, `latin2`, `latin9`, `cp1250`, `cp1251`, `cp1252`, `macintosh`.

## Using it

### Opening a file

Nothing to do. The encoding of a file is found from its bytes, in this order:

1. A byte order mark says so: UTF-8, UTF-16 LE or UTF-16 BE. The mark is not part of the text,
   and is written back on save.
2. UTF-16 without a mark: the file has an even number of bytes and, in its first 4096, at
   least half of the bytes at odd places are zero and none at even places is (little endian),
   or the other way round (big endian). That is what text in Latin letters looks like.
3. Bytes that are valid UTF-8 are UTF-8.
4. Anything else is read as `fallback_encoding`, Windows 1252 unless you set another.

In a single-byte encoding every byte is a character, so such a file is never damaged by being
opened: a byte the encoding leaves undefined reads as the control character of the same
number, and is written back as that byte.

The status bar names the encoding of the active file when it is not plain UTF-8:
`Western (Windows 1252)`, `UTF-8 with BOM`, `UTF-16 LE with BOM`. A click on it is Reopen with
Encoding. When bytes could not be read in the file's encoding (a file reopened as UTF-8 that is
not, half a surrogate pair in UTF-16), they show as `�` and the status bar adds `, damaged`:
saving such a file writes the `�`, so reopen it with the right encoding first.

### Reopen with Encoding

When the guess is wrong (Cyrillic text shown as accented letters, say), **File > Reopen with
Encoding…** (`reopen-with-encoding`) lists the encodings; the one chosen reads the file's bytes
on disk again. The file then keeps that encoding: it is saved in it, and read in it again when
it changes on disk.

- A file with unsaved changes is not reopened: save or undo them first.
- A file with a byte order mark is read without it when the mark is the chosen encoding's;
  otherwise its bytes are text like the rest.
- `reopen-with-encoding:NAME` does the same without the list, for a key or a script:
  `reopen-with-encoding:windows-1251`.

### Save with Encoding

**File > Save with Encoding…** (`save-with-encoding`) lists the encodings, the Unicode ones
with and without a byte order mark, and saves the file in the one chosen, which it keeps from
then on. A new file that has no name yet is asked for one, as Save does.
`save-with-encoding:NAME` does the same without the list: `save-with-encoding:iso-8859-1`,
`save-with-encoding:utf-8-bom`.

### Characters an encoding cannot write

A single-byte encoding has 256 characters. When the text holds one the file's encoding has no
byte for, the save is refused and the status bar says which and where:

```
not saved: Western (ISO 8859-1) cannot write '€' (U+20AC) at line 3, column 9. Save with
Encoding chooses another
```

Nothing is written, the file on disk stays as it was and the tab stays marked as changed. This
holds for Save, Save As, Save All, autosave and Save with Encoding. Remove the character, or
save with an encoding that has it (UTF-8 has them all).

### EditorConfig

`charset` in an `.editorconfig` decides the encoding a file is saved in: `utf-8` (no mark),
`utf-8-bom`, `latin1` (ISO 8859-1), `utf-16be`, `utf-16le`. A file written as UTF-16 for the
first time gets a byte order mark; one that is UTF-16 already keeps what it has. Save with
Encoding does not go against the rule: it says that an `.editorconfig` sets the file's charset.
Save As checks the text against the new path's charset before it writes anything. If a
character cannot be written, the original tab keeps its encoding.
See [EditorConfig](editorconfig.md).

### What else reads files this way

- **Project search** reads files as tabs do, so text is found in Latin-1 and UTF-16 files.
- **Git change marks**, **Compare with Saved**, **the review** and **local history** read what
  git or the disk has as the file is read, so a line with an accent is not shown as changed.
- **Large files** read in the background have their encoding found the same way.
- **Collaboration**: the host reads and writes the file; guests get its text. A save the
  host's encoding cannot write is refused, and the guest is told why.

## Settings

```jsonc
{
    // What reads a file that has no byte order mark and is not valid UTF-8:
    // "windows-1252" (default), "iso-8859-1", "iso-8859-15", "iso-8859-2", "windows-1250",
    // "windows-1251", "mac-roman", or "utf-8", which replaces the bytes that are not UTF-8
    // with U+FFFD and calls the file damaged. A value that is none of these is ignored.
    "fallback_encoding": "windows-1252",
}
```

The setting applies to files opened after it changes; a file already open keeps how it was
read (Reopen with Encoding reads it again).

## Limits

- Only the encodings above. No UTF-32, no multi-byte encodings of East Asia (Shift JIS,
  EUC-JP, GBK, Big5, EUC-KR), no other code pages (Greek, Turkish, Hebrew, Arabic, KOI8-R).
  A UTF-32 file with a little endian mark is taken for UTF-16.
- Among single-byte encodings nothing is guessed: bytes that are not UTF-8 are read as
  `fallback_encoding`, whatever language they are in. UTF-16 without a mark is recognised only
  by the rule above: text with few Latin letters (Chinese, say) is not, and is read with
  Reopen with Encoding.
- The encoding chosen with Reopen with Encoding or Save with Encoding is kept while the file
  is open, not in the session: after the tab is closed or Wye restarts, the file is detected
  again. A file saved with a byte order mark, or in an encoding the detection finds, comes
  back the same; a file reopened as, say, Windows 1251 comes back as `fallback_encoding`.
- New files are UTF-8; there is no setting for another default. `.editorconfig`'s `charset`
  and Save with Encoding choose otherwise.
- A file whose text starts with the character U+FEFF, saved without a byte order mark in a
  Unicode encoding, is read back as a file with a mark.
- Changes of a file that is not UTF-8 are staged whole, from the git panel: Stage Change,
  Stage Selected Lines and Unstage Selected Lines refuse it.
- The review takes a file with zero bytes near its start for binary, which a UTF-16 file is to
  it; project search and tabs read it.
- The agent's tools read a file on disk only when it is UTF-8; a file in another encoding is
  read through its open tab, and the agent's search passes such files over unless they are open.
- A remote project (ssh, a container) and a folder shared by `wye-host` read files with the
  default fallback, Windows 1252: `fallback_encoding` is not sent to the far side, and Reopen
  with Encoding and Save with Encoding are refused for a file read on another machine.
- A file over 4 GB does not open, whatever its encoding; a UTF-16 file takes up to one and a
  half times its size as text.
- The converters (`src/text/encoding.c`) have unit tests, property tests, a fuzz target
  (`fuzz_encoding`) and were mutation tested; the tables are checked against Python's codecs
  by their hash. Opening, saving, the two commands, the status bar, `.editorconfig` and git's
  marks are covered by application tests (`tests/app/encodings/`). Not tried by a person on
  real files from Windows or the classic Mac OS, and not on Linux beyond the headless tests.
