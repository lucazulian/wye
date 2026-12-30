# EditorConfig

Wye follows the `.editorconfig` files of a project ([EditorConfig](https://editorconfig.org)):
the rules a project writes for how its files are indented, how their lines end and what is done
to white space. They win over the settings and over a language's own conventions, for the files
their sections name.

## Using it

Nothing to do: a file opened, saved under another name or renamed reads the `.editorconfig`
files of its folder and of every folder above it, up to the root of the disk or the first one
that says `root = true`. A nearer file wins over a farther one, and a later section over an
earlier one in the same file. A `.editorconfig` saved in Wye, or changed by another program
(seen at the next look at the project), applies at once to the open files.

Save As applies `charset` and `end_of_line` for the destination on the first write. For
example, saving a UTF-8 file as a name that matches `charset = latin1` writes Latin-1 if
every character fits. Otherwise Wye points to the first character it cannot write and
leaves the tab and the destination unchanged.

| Key | What Wye does with it |
| --- | --- |
| `indent_style` | `tab` or `space`: what Tab and new lines indent with |
| `indent_size` | Columns of one level of indentation; `tab` takes `tab_width` |
| `tab_width` | Columns of a tab character; defaults to `indent_size` |
| `end_of_line` | `lf` or `crlf`: the file is written with these line endings (`cr` is not written) |
| `charset` | The encoding the file is saved in: `utf-8` (no byte order mark), `utf-8-bom`, `latin1` (ISO 8859-1), `utf-16be`, `utf-16le`. A file written as UTF-16 for the first time gets a byte order mark; one that is UTF-16 already keeps what it has. See [Encodings](encodings.md) |
| `trim_trailing_whitespace` | `true` or `false`: the white space at the end of lines is taken away on save, or kept, whatever `remove_trailing_whitespace_on_save` says |
| `insert_final_newline` | `true` or `false`: a line break is added at the end on save, or not, whatever `ensure_final_newline_on_save` says |
| `max_line_length` | A wrap guide at that column, as `wrap_guides` draws them (not when `show_wrap_guides` is false); `off` for none |
| `root` | In the preamble: no file above this one is read |

Section names are globs, as the specification has them: `*` (no `/`), `**`, `?`, `[abc]`,
`[!abc]`, `{a,b}`, `{1..10}`, a backslash before a character to take it as it is. A name with no
`/` matches the file name in any folder below; one with a `/` is a path from the folder of the
`.editorconfig`. `unset` takes a key back to what the settings say. Keys and values are not case
sensitive; unknown keys are passed over.

The indentation shows with the `indent` query of the application tests and in what Tab does;
the line endings, the encoding, the byte order mark and the white space on save are applied by
Cmd+S and by autosave (autosave leaves the white space alone, see [Editing](editing.md)).

## Settings

```jsonc
{
    // Follow the .editorconfig files above a file: true or false. Default: true.
    "editorconfig": true,
}
```

## Limits

- Only the keys above are applied. `end_of_line = cr` is not written.
- `charset` decides how a file is saved, not how it is read: the encoding of a file is found
  from its bytes (see [Encodings](encodings.md)). A file saved under a `charset` that has no
  byte for one of its characters (`latin1` and a euro sign) is not saved, and the status bar
  says which character. Save with Encoding does not go against a `charset` rule.
- A remote project's files and files of another Wye (collaboration) have no EditorConfig rules:
  only local files do.
- The files are read when a file is opened, named or renamed, when one is saved in Wye and when
  the project is scanned again; a `.editorconfig` outside the project changed by another program
  is seen at the next of these.
- Malformed lines, sections and values are ignored, as are names longer than 4096 bytes. A glob
  is matched in time proportional to its length times the path's (fuzzed by `fuzz_editorconfig`).
- Checked by unit tests, property tests, a fuzz target and application tests with files written
  by the tests; not against the specification's own test suite.
