# Spell checking

Wye underlines misspelled words with a dotted line: in comments and strings of code, and in
the whole of text files and Markdown outside its code. Names of code (`parse_log`, `getValue`),
paths, addresses, file names and words next to digits are left alone. Suggestions replace a
word in one step, and words can be added to your own dictionary or to the project's.

No library and no network: the words come from the word lists already on your system, or from
the lists you name in the settings. A Hunspell dictionary of any language works, with its affix
rules: see [A dictionary in another language](#a-dictionary-in-another-language).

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
| The commit message of the git panel, the message box of the agent panel, a comment of the review | Everything (underlined only: the actions work in a file's tab) |

Inside prose, a run of characters without blanks is skipped whole when it looks like code: it
holds `/`, `\`, `@`, `_`, `=`, `<`, `>`, brackets or braces, `::`, `()`, a dot between letters
(`app.c`, `e.g`), a digit next to a letter (`utf8`), or capitals inside a word (`getValue`,
`HTTPServer`). Words of fewer than three letters and words in capitals only (`NASA`, `JSON`)
are never checked. A word is known when the dictionary has it, or makes it:

- in any case: `Perché`, `CITTÀ`, `ΛΟΓΟΣ` and `Привет` are the words of `perché`, `città`,
  `λογος` and `привет` (Latin, Greek and Cyrillic letters);
- with the affix rules of a Hunspell `.aff`: `gatti` and `parlavamo` from `gatto` and
  `parlare` of the Italian dictionary;
- after an elision of up to seven letters and an apostrophe: `l'albero`, `dell'anno`, `c'è`,
  `qu'il`, `lorsqu'on`, when the word after it is known;
- with a common English ending: `files`, `parsed`, `running`, `stopped`, `happier`,
  `classes`, `file's`, or a prefix: `unhappy`, `reload`. `"english_endings": false` turns
  these off, for a dictionary of another language with its `.aff`: they would let some of its
  misspellings through (`casas` from `casa`).

Common words of programs (`args`, `struct`, `json`, `regex`...) and English contractions
(`don't`, `it's`) are always known.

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

A list has one word per line; lines starting with `#` are comments. Hunspell's `.dic` files
are read too: the first line, a count, is skipped, and when the `.aff` of the same name is beside
the `.dic` (`it_IT.aff` for `it_IT.dic`), its rules are applied:

| `.aff` | What Wye does with it |
| --- | --- |
| `PFX`, `SFX` | Prefixes and suffixes with their strip, add and condition; a prefix and a suffix together when both allow cross products (`Y`) |
| `FLAG` | `char` (the default, one character), `long` (two), `num` (numbers and commas), `UTF-8` |
| `AF` | Aliases: a `.dic` word with `/3` has the flags of the third `AF` line |
| `NEEDAFFIX` | The word is a stem only, known through its affixes |
| `FORBIDDENWORD`, `ONLYINCOMPOUND` | The word is left out |
| `SET` | `UTF-8`, `ISO8859-1` and `ISO8859-15` (both files in it) |

A `.dic` without an `.aff` beside it is a list: the flags after `/` are dropped. The words of
a list are UTF-8; a word that is not is left out.

When no word list is found, nothing is marked: the status bar says "spell checking: no
dictionary found" when an action is used.

### A dictionary in another language

Any dictionary of LibreOffice or Hunspell works as it is: download the `.dic` and the `.aff`
into one folder, and name the `.dic` in the settings. For Italian:

```sh
mkdir -p ~/.config/wye/dictionaries
cd ~/.config/wye/dictionaries
curl -fLO https://raw.githubusercontent.com/LibreOffice/dictionaries/master/it_IT/it_IT.dic
curl -fLO https://raw.githubusercontent.com/LibreOffice/dictionaries/master/it_IT/it_IT.aff
```

`"dictionaries"` replaces the system's lists: name the English one too to keep it.

```jsonc
"spell_check": {
    "dictionaries": ["/usr/share/dict/words", "~/.config/wye/dictionaries/it_IT.dic"],
    // Only when the English list is not wanted: Italian has its own suffixes.
    "english_endings": true,
},
```

The dictionaries are read again when the settings are saved, or when Check Spelling is turned
on again. French, Spanish, Portuguese, Catalan, Russian and Greek work the same way. German,
Dutch and the Nordic languages do too, but for their compound words, which are marked.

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
        // The common English endings and prefixes tried on every word ("files" from "file").
        // Default: true.
        "english_endings": true,
        // Word lists or Hunspell .dic files, with the .aff of the same name beside them:
        // absolute, from ~, or from the project's folder. At most 8. Default: none, and then
        // the system's.
        "dictionaries": ["~/Library/Spelling/en_US.dic", "docs/words.txt"],
    },
}
```

## Limits

- The dictionaries are read when the settings are, and when Check Spelling is turned on: a
  dictionary file changed by another program is read again only then. Words added from Wye
  count at once.
- Of the Hunspell affix rules, these are not applied: rules that carry flags of their own
  (`SFX A 0 s/B`, affixes on affixes), compounds (`COMPOUNDFLAG` and the rest), `CIRCUMFIX`,
  `KEEPCASE`, `ICONV` and `OCONV`. Encodings other than UTF-8, ISO8859-1 and ISO8859-15 are not
  read.
- Case is ignored for Latin (Latin-1 and Latin Extended-A), Greek and Cyrillic letters. The
  final sigma counts as a sigma, and the dotless i as an i, so suggestions show `σ` and `i`
  for them.
- Suggestions are the words within two edits (a letter added, removed, changed, or two
  swapped), at most eight, the closest first; a word further off has none. Forms made by affix
  rules are suggested only one edit away.
- In the message box of the agent panel, the commit message and a comment of the review,
  misspelled words are underlined, but the suggestions, Add to Dictionary and Next Misspelling
  act on a file's tab only. The messages of the agent's conversation are not checked.
- Excerpts (search results, references, the review) are not checked.
- Next Misspelling and the context menu check files up to 2 MB.
