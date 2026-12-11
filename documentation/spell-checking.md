# Spell checking

Wye underlines misspelled words with a dotted line: in comments and strings of code, and in
the whole of text files and Markdown outside its code. Names of code (`parse_log`, `getValue`),
paths, addresses, file names and words next to digits are left alone. Suggestions replace a
word in one step, and words can be added to your own dictionary or to the project's.

No library and no network: the words come from the word lists already on your system, or from
the lists you name in the settings.

## Using it

A misspelled word gets a dotted line under it, in the theme's `diagnostic_info` color. The word
being typed is not marked until the cursor leaves it.

| Key (macOS) | Action | Menu | What it does |
| --- | --- | --- | --- |
| Cmd+; | `spell-next` | Edit > Spelling > Next Misspelling | Selects the next misspelled word of the file, round its end |
| | `spell-previous` | Edit > Spelling > Previous Misspelling | Selects the previous one |
| Cmd+Shift+; | `spell-suggest` | Edit > Spelling > Spelling Suggestions…; editor menu on the word | Lists the known words closest to the one at the cursor; the one chosen replaces it (Cmd+Z brings the word back). The list ends with the two Add entries |
| | `spell-add-word` | Edit > Spelling > Add to Dictionary; editor menu on the word | Adds the word at the cursor to your own dictionary |
| | `spell-add-word-to-project` | Edit > Spelling > Add to Project Dictionary; editor menu on the word | Adds it to the project's dictionary |
| | `toggle-spell-check` | Edit > Spelling > Check Spelling | Turns spell checking on or off for this run |

A right click on a misspelled word puts Spelling Suggestions…, Add to Dictionary and Add to
Project Dictionary at the top of the editor's menu.

## What is checked

| Where | What |
| --- | --- |
| Code | The comments and the strings. With `"names": true`, also the names of functions, types, variables, properties and constants, split at `_`, digits and capitals (`parseHTTPHeader` is parse, HTTP, Header) |
| Markdown | Everything but code spans, code blocks and links |
| Text files and files of no known language | Everything |
| The commit message of the git panel | Everything |

Inside prose, a run of characters without blanks is skipped whole when it looks like code: it
holds `/`, `\`, `@`, `_`, `=`, `<`, `>`, brackets or braces, `::`, `()`, a dot between letters
(`app.c`, `e.g`), a digit next to a letter (`utf8`), or capitals inside a word (`getValue`,
`HTTPServer`). Words of fewer than three letters and words in capitals only (`NASA`, `JSON`)
are never checked. A word is known when the dictionary has it in any case, or has it without a
common English ending: `files`, `parsed`, `running`, `stopped`, `happier`, `classes`,
`file's`, or a prefix: `unhappy`, `reload`. Common words of programs (`args`, `struct`, `json`,
`regex`...) and English contractions (`don't`, `it's`) are always known.

## Dictionaries

They are read in the background when the settings are read, in this order:

1. The word lists of `"dictionaries"` in the settings. When there are none, the system's:
   `/usr/share/dict/words` (on macOS and most Linux systems), and Hunspell's `en_US.dic` or
   `en_GB.dic` in `/usr/share/hunspell`, `/usr/share/myspell`, `/usr/local/share/hunspell` or
   `/opt/homebrew/share/hunspell` (`brew install hunspell` and a dictionary, or the
   `hunspell-en-us` package).
2. Your own dictionary, `dictionary.txt` in the configuration folder (see
   [settings.md](settings.md)).
3. The project's, `.wye/dictionary.txt` in the project folder, which can be committed for
   everybody working on it.

A list has one word per line. Hunspell's `.dic` files are read too: the first line, a count,
is skipped, and what follows a `/` (the affix flags) is dropped; the affixes themselves are not
applied, which the common English endings above make up for. Lines starting with `#` are
comments. A dictionary in another language works the same way, with its own words; the
endings tried are only English ones.

When no word list is found, nothing is marked: the status bar says "spell checking: no
dictionary found" when an action is used.

## Settings

```jsonc
{
    // true or false alone is "enabled".
    "spell_check": {
        // Default: true.
        "enabled": true,
        // Also the names of code (functions, types, variables...), split into their words.
        // Default: false.
        "names": false,
        // Word lists or Hunspell .dic files: absolute, from ~, or from the project's folder.
        // At most 8. Default: none, and then the system's.
        "dictionaries": ["~/Library/Spelling/en_US.dic", "docs/words.txt"],
    },
}
```

## Limits

- The dictionaries are read when the settings are, and when Check Spelling is turned on: a
  dictionary file changed by another program is read again only then. Words added from Wye
  count at once.
- Hunspell affix rules are not applied; only English endings and a few prefixes are tried.
- Suggestions are the words within two edits (a letter added, removed, changed, or two
  swapped), at most eight, the closest first; a word further off has none.
- Excerpts (search results, references, the review) are not checked.
- Next Misspelling and the context menu check files up to 2 MB.
