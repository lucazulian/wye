# Snippets

A snippet is a piece of text with places to fill in, inserted from the completion list by
typing its prefix. Language servers offer snippets of their own; this page is about the ones
you write. They are read from JSON files in the `.code-snippets` format, so snippet files
written for other editors that use it work as they are.

## Using them

Type the start of a snippet's prefix: the completion list opens with the snippets whose prefix
begins with what you typed, marked `snip`, beside the language server's items when there is a
server. The list shows the snippet's description (or its name) on the right and its body beside
the list. Ctrl+Space (`complete`) asks for the list at any time; on an empty line, or after a
space, it shows every snippet of the language.

Enter or Tab inserts the snippet. Its first placeholder is selected: type to replace it. Tab
goes to the next placeholder, Shift+Tab back to the previous one, and after the last one the
cursor goes where the snippet ends (`$0`). Escape, or moving the cursor out of the snippet,
leaves it.

With several cursors, the snippet is inserted at each of them, and every placeholder is
selected in every copy at once: what you type goes into all of them, and Tab moves all the
cursors on together.

| Keys | Menu | Action | What it does |
| --- | --- | --- | --- |
| (typing), Ctrl+Space | | `complete` | Shows the completion list, snippets included |
| Enter, Tab | | `completion-confirm`, `completion-accept` | Inserts the selected snippet |
| Tab, Shift+Tab | | `indent`, `outdent` | Next and previous placeholder |
| | Wye > Settings > Configure Snippets | `configure-snippets` | Opens your snippets file for the language of the file in front |
| Tab | Edit > Templates > Expand Template | `expand-template` | Expands the snippet whose prefix is typed in full before the cursor |
| Cmd+J | Edit > Templates > Insert Template… | `insert-template` | Inserts a snippet chosen by name |
| Cmd+Alt+J | Edit > Templates > Surround With… | `surround-with-template` | Puts the selected lines inside a snippet |

## Snippet files

| File | Snippets for |
| --- | --- |
| `<config>/snippets/<language>.json` | One language, named as Wye names it: `c`, `cpp`, `rust`, `python`, `javascript`, `typescript`, `go`... (see [Languages](languages.md)). A file with no language uses `plaintext` |
| `<config>/snippets/snippets.json` | Every language, or those its snippets' `"scope"` names |
| `<config>/snippets/*.code-snippets` | The same: global `.code-snippets` files can be copied in as they are |
| `.wye/snippets/` in the project | The same three kinds of file, for this project, after your own |

`<config>` is the configuration folder (`~/.config/wye`, see [Settings](settings.md)).
Wye > Settings > Configure Snippets, or the action `configure-snippets`, opens
`<config>/snippets/<language>.json` for the language of the active file, or `snippets.json`
when no file is open, and makes it from a template when it does not exist.

Files are read again when one of them is added, changed or removed, at the next completion: a
saved change applies at once, without a restart. A file that cannot be read is skipped, the
others still are, and the status bar says which file and why.

A file is a JSON object; each member is one snippet, named by its key:

```jsonc
// <config>/snippets/c.json
{
    "For loop": {
        // A string, or a list of strings: each one offers the snippet.
        "prefix": ["fori", "for"],
        // A string, or a list of lines joined with line breaks.
        "body": [
            "for (int ${1:i} = 0; $1 < ${2:count}; $1++) {",
            "\t$0",
            "}"
        ],
        // Optional: shown in the list instead of the name.
        "description": "A counting loop",
    },
}
```

In `snippets.json` and `*.code-snippets`, `"scope"` lists the languages a snippet is for,
separated by commas (`"scope": "c,cpp"`); without it the snippet is for every language. In a
`<language>.json` file, `"scope"` is ignored. Comments and trailing commas are allowed, as in
the settings. A snippet without a prefix or a body is skipped. Limits: 1 MB per file, 10,000
snippets, 16 prefixes per snippet.

### The body

| Syntax | Meaning |
| --- | --- |
| `$1`, `$2`... | Tab stops, visited in order |
| `${1:text}` | A tab stop with a placeholder, selected when the stop is reached |
| `$1` again after `${1:text}` | The same placeholder, edited together with the first |
| `${1|one,two|}` | A choice: the first option is inserted |
| `$0` | Where the cursor ends; the end of the snippet when there is none |
| `$NAME`, `${NAME:default}` | A variable (see below); its default, or nothing, when it has no value |
| `${1/regex/format/options}` | Tab stop 1's text, transformed (see below); it follows the stop's text as you leave it |
| `${NAME/regex/format/options}` | A variable's value, transformed |
| `\$`, `\}`, `\\` | A literal `$`, `}` or `\` |
| A tab at the start of a line | One level of indentation, as the file indents (spaces or a tab) |

Lines after the first start at the indentation of the line the snippet is inserted on.

### Variables

| Variable | Value |
| --- | --- |
| `TM_SELECTED_TEXT` | The text selected when the snippet was inserted (up to 1 MB) |
| `TM_CURRENT_LINE` | The cursor's line |
| `TM_CURRENT_WORD` | The word at the cursor |
| `TM_LINE_INDEX`, `TM_LINE_NUMBER` | The cursor's line, from 0 and from 1 |
| `CURSOR_INDEX`, `CURSOR_NUMBER` | The primary cursor's place among the cursors, from 0 and from 1 |
| `TM_FILEPATH` | The file's absolute path |
| `TM_FILENAME`, `TM_FILENAME_BASE` | The file's name, with and without its last extension |
| `TM_DIRECTORY` | The folder the file is in |
| `RELATIVE_FILEPATH` | The file's path as the tab shows it, inside the project |
| `WORKSPACE_FOLDER`, `WORKSPACE_NAME` | The project's folder, and its name |
| `CLIPBOARD` | The text on the clipboard |
| `LINE_COMMENT`, `BLOCK_COMMENT_START`, `BLOCK_COMMENT_END` | The comment markers of the file's language |
| `CURRENT_YEAR`, `CURRENT_YEAR_SHORT` | `2026`, `26` |
| `CURRENT_MONTH`, `CURRENT_MONTH_NAME`, `CURRENT_MONTH_NAME_SHORT` | `03`, `March`, `Mar` |
| `CURRENT_DATE`, `CURRENT_DAY_NAME`, `CURRENT_DAY_NAME_SHORT` | `07`, `Saturday`, `Sat` |
| `CURRENT_HOUR`, `CURRENT_MINUTE`, `CURRENT_SECOND` | Two digits each, on a 24-hour clock |
| `CURRENT_SECONDS_UNIX` | Seconds since 1970 |
| `CURRENT_TIMEZONE_OFFSET` | The local time's offset from UTC: `+01:00` |
| `RANDOM`, `RANDOM_HEX` | Six random decimal digits, six random hexadecimal ones |
| `UUID` | A random version 4 UUID |

The date and time are local, and the names are English. An untitled tab has no file: the file
variables are empty there, and give their default.

### Transformations

`${1/regex/format/options}` writes tab stop 1's text, or a variable's value, with the first
match of `regex` replaced by `format` (every match with the option `g`; `i` ignores case). The
regular expression is Wye's own, as in find and replace (see [Editing](editing.md)). In the
format:

| Syntax | Meaning |
| --- | --- |
| `$1`, `${1}` | Group 1 of the match (`$0` the whole match) |
| `${1:/upcase}`, `${1:/downcase}`, `${1:/capitalize}` | The group in capitals, in small letters, with its first letter capital |
| `${1:/camelcase}`, `${1:/pascalcase}` | The group's words joined, as `myName` and `MyName` |
| `${1:+text}` | `text` when group 1 matched something, else nothing |
| `${1:?yes:no}` | `yes` when group 1 matched something, else `no` |
| `${1:-text}`, `${1:text}` | The group, or `text` when it matched nothing |
| `\$`, `\/`, `\\` | A literal `$`, `/` or `\` |

```jsonc
{
    // #ifndef MAIN_H in main.h
    "Guard": { "prefix": "guard", "body": "#ifndef ${TM_FILENAME/(\\w+)\\.(\\w+)/${1:/upcase}_${2:/upcase}/}" },
    // count = COUNT; once count is typed and Tab pressed
    "Field": { "prefix": "field", "body": "${1:name} = ${1/(.*)/${1:/upcase}/};" },
}
```

A transformation of a tab stop is written again each time Tab or Shift+Tab leaves a stop, with
the text the stop has then.

A prefix may start with punctuation: with a prefix `#inc`, typing `#in` offers it, and the
snippet replaces the `#` too. A prefix is matched from its start, letter case aside, and only at
the start of a word: `fo` offers `fori`, `xfo` does not.

## Templates and contexts

Wye's own Python live templates (`main`, `iter`, `itere`, `prop`, `props`, `super`, `compl`...)
are snippets built in, after yours and the project's. A snippet may name where it is offered
with `"context"`: `statement`, `expression`, `class`, `toplevel`, `comment`, `string`,
`surround` or `anywhere` (the default), a string or a list. Tab expands an abbreviation typed
in full (`snippets.expand_with_tab`), Insert Template (Cmd+J) inserts one by name, and Surround
With (Cmd+Alt+J) puts the selected lines in one that uses `$TM_SELECTED_TEXT`. See
[Python refactoring](refactoring.md#live-templates) for the list, the contexts and how
PyCharm's template variables are written as snippet variables.

## Trust

The project's snippets are read without [trusting the folder](projects-and-files.md): they are
text offered in the list, shown before it is inserted, and nothing in them runs. Variables
take the values listed above, which Wye computes itself, never the output of a command.

## Limits

- A variable Wye does not know gives its default, or nothing; it is not turned into a
  placeholder named after it.
- With several cursors, the variables take the primary cursor's values in every copy
  (`TM_CURRENT_LINE` is the primary cursor's line everywhere, and `CURSOR_INDEX` the same
  number in each copy).
- A snippet chosen from the completion list replaced the prefix typed, so `TM_SELECTED_TEXT`
  is empty there unless a selection was kept.
- A transformation of a tab stop is updated when Tab or Shift+Tab leaves a stop, not at each
  key, and not when the snippet is left with Escape or by moving out of it. A regular
  expression that does not compile, or does not match, leaves the text as it is. Formats
  with nested `${...}` inside the text of `:+`, `:?` or `:-` are not read.
- `/upcase` and the other case changes cover the letters of the case commands (see
  [Editing](editing.md)); `/camelcase` and `/pascalcase` split words at anything that is not an
  ASCII letter or digit.
- A choice inserts its first option; the others are not offered in a list.
- Snippets are not offered to a guest of a shared project, whose completion comes from the
  host's language server.
- While a snippet is being filled in, typing a word that begins a prefix opens the list again,
  and Tab then takes the item rather than moving to the next stop; Escape closes the list first.
