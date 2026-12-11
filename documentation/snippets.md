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
| `$NAME`, `${NAME:default}` | A variable: its default, or nothing |
| `\$`, `\}`, `\\` | A literal `$`, `}` or `\` |
| A tab at the start of a line | One level of indentation, as the file indents (spaces or a tab) |

Lines after the first start at the indentation of the line the snippet is inserted on.

A prefix may start with punctuation: with a prefix `#inc`, typing `#in` offers it, and the
snippet replaces the `#` too. A prefix is matched from its start, letter case aside, and only at
the start of a word: `fo` offers `fori`, `xfo` does not.

## Trust

The project's snippets are read without [trusting the folder](projects-and-files.md): they are
text offered in the list, shown before it is inserted, and nothing in them runs. Variables
expand to their default, never to the output of a command.

## Limits

- Variables (`$TM_FILENAME`, `$CURRENT_YEAR`...) are not computed: they give their default, or
  nothing. Transformations (`${1/(.*)/${1:/upcase}/}`) are ignored.
- A choice inserts its first option; the others are not offered in a list.
- Snippets are not offered to a guest of a shared project, whose completion comes from the
  host's language server.
- While a snippet is being filled in, typing a word that begins a prefix opens the list again,
  and Tab then takes the item rather than moving to the next stop; Escape closes the list first.
- There is no command that inserts a snippet by name, without its prefix.
