# Modal editing

Wye can take Vim's keys or Helix's over its own in the editors. Both are off by default, and
both are a layer over Wye's editing: every change they make is one undo step made of ordinary
edits, so undo, collaboration, the local history and the language servers see nothing
different. Wye's own keys keep working where the mode does not use them: Cmd keys always, and
the keys a mode leaves alone (Shift+arrows, Alt+arrows, F keys...).

- **Vim**: an operator, then what it acts on. `d2w` deletes two words, `ci"` changes the text
  between quotes, `yap` yanks a paragraph. Normal, Insert, Visual (characters, lines and a
  block), Replace and Operator-pending modes; counts, registers, `.`, marks, macros, search
  and a `:` command line.
- **Helix**: the selection first, then what to do with it. `w` selects a word, `d` deletes the
  selection. Select (extend) mode, match mode `m`, goto mode `g`, the space menu and
  multiple selections.

![Vim mode: the body of a function selected by lines with ViB, V-LINE in the status bar](screenshots/modal-editing.png)

The mode applies to text tabs: files, excerpts (search results, references), SQL consoles,
request files and Python files with cells. The fields of the window (find, the picker, the
agent's message box...), a notebook's cells, a review and a comparison keep Wye's own keys.

## Turning it on

| Action | Menu | What it does |
| --- | --- | --- |
| `modal-editing-vim` | Edit > Modal Editing > Vim | Sets `"modal_editing": "vim"` in settings.json |
| `modal-editing-helix` | Edit > Modal Editing > Helix | Sets `"modal_editing": "helix"` |
| `modal-editing-off` | Edit > Modal Editing > Off | Sets `"modal_editing": "off"` |
| `modal-normal-mode` | Edit > Modal Editing > Normal Mode | Leaves what is pending and enters Normal mode |
| `modal-insert-mode` | Edit > Modal Editing > Insert Mode | Enters Insert mode |

None has a default key. The Settings tab has the same choices under "Modal editing". Each tab
has its own mode; the registers, the last search, the last change for `.`, the macros and the
command-line history are shared by the tabs of a project.

## What is shown

- The status bar shows the mode at its left, in a pill: `NORMAL`, `INSERT`, `VISUAL`,
  `V-LINE`, `V-BLOCK`, `REPLACE`, `O-PENDING`, `COMMAND` (Vim); `NOR`, `INS`, `SEL` (Helix).
  While a macro is recorded it says `recording @q`.
- The keys of a command not yet complete (`"a2d`) are shown in the middle of the status bar,
  before any message. The command line (`:`, `/`, `?`, and Helix's prompts `select:`,
  `split:`, `keep:`, `remove:`) is written there, with its cursor.
- The cursor takes the shape the settings give each mode: a block in Normal mode, a bar in
  Insert mode, an underline in Replace and Operator-pending modes by default. In Visual mode
  and in Helix, the cursor of a selection is drawn on its last character, not after it.
- The text yanked is highlighted for `highlight_yank_ms`.
- With `relative_numbers_in_normal`, line numbers count from the cursor's line in every mode
  but Insert and Replace.

## Keys

Keys are Vim's and Helix's own. A key a mode does not use goes to Wye's keymap, so for example
Cmd+S saves in every mode, and Cmd+P opens the file finder.

On macOS, Ctrl keys are free and the modes take the ones they use (Ctrl+V, Ctrl+R, Ctrl+D...).
On Linux and other systems Ctrl is Wye's Cmd: with `ctrl_keys` on (the default) the modes take
the Ctrl keys they use there too, so Ctrl+V starts a block rather than pasting in Normal mode,
and Ctrl+W deletes a word in Insert mode; with it off they are Wye's, and Escape, the letters and
the command line are left to the modes. Cmd keys on macOS are never taken.

### Vim: Normal mode

Counts go before a command, an operator or a motion (`3dw`, `d3w`, `2d3w`). A register goes
before them, as `"a`; a capital letter appends to the register.

| Motions | |
| --- | --- |
| `h` `j` `k` `l`, arrows, Space, Backspace, Enter, `+` `-` `_` | Characters and lines |
| `w` `W` `b` `B` `e` `E` `ge` `gE` | Words and WORDS |
| `0` `^` `$` `g_` `\|` Home End | In the line; `\|` goes to a column |
| `gg` `G` | First line, last line, or line N with a count |
| `f` `F` `t` `T` and `;` `,` | To a character on the line, and again |
| `%` `{` `}` | The matching bracket; paragraphs |
| `H` `M` `L` | Top, middle and bottom of the view |
| `/` `?` `n` `N` `*` `#` `g*` `g#` | Search; the word under the cursor (`g*` not as a whole word) |
| `` `a `` `'a` ` `` ` `''` | A mark; the line of a mark; the place before the last jump |
| Ctrl+D Ctrl+U Ctrl+F Ctrl+B | Half a page, a page |
| `gj` `gk` | As `j` and `k` |

| Operators (each doubled acts on lines: `dd`, `cc`, `yy`, `>>`, `gUU`, `gcc`) | |
| --- | --- |
| `d` `c` `y` | Delete, change, yank |
| `>` `<` | Indent, outdent |
| `g~` `gu` `gU` | Swap case, lowercase, uppercase |
| `gc` | Comment or uncomment lines, with the language's line comment |

| Text objects, after an operator or in Visual mode: `i` inner, `a` around | |
| --- | --- |
| `w` `W` `s` `p` | Word, WORD, sentence, paragraph |
| `(` `)` `b`, `[` `]`, `{` `}` `B`, `<` `>` | Inside brackets |
| `"` `'` `` ` `` | Inside quotes, on the line |
| `t` | An HTML or XML tag |
| `i` | Lines of the same indentation (`ii`, `ai` with the line above) |
| `f` | The function or other symbol of the outline around the cursor |

| Commands | |
| --- | --- |
| `x` `X` `s` `S` `D` `C` `Y` | Shorthands of `dl` `dh` `cl` `cc` `d$` `c$` `yy` |
| `p` `P` `gp` `gP` | Put after, before; and leave the cursor after the text |
| `J` `gJ` | Join lines, with or without a space |
| `r` | Replace characters under the cursor (`3rx`) |
| `~` | Swap the case of characters |
| `u` Ctrl+R | Undo, redo |
| `.` | Repeat the last change, with a new count if given |
| `i` `a` `I` `A` `o` `O` `gI` `gi` | Insert mode, at those places (`gi`: where Insert mode was last left) |
| `R` | Replace mode |
| `v` `V` Ctrl+V `gv` | Visual mode by characters, lines, a block; the last Visual selection again |
| Ctrl+A Ctrl+X | Add to and subtract from the number at or after the cursor |
| `m` | Set a mark `a` to `z` |
| `q` `@` `@@` `@:` | Record a macro into a register; play it; play the last again; repeat the last `:` |
| `&` | Repeat the last `:s` on the line |
| `:` | The command line (with a count: `:.,.+N-1`) |
| `zz` `zt` `zb` | Scroll the cursor's line to the middle, top, bottom |
| `za` `zc` `zo` | Fold: toggle (Wye's `toggle-fold` for all three) |
| `ZZ` `ZQ` | Save and close the tab; close it |
| `gd` `gD` `gr` `K` Ctrl+] | Definition, type definition, references, hover, definition |
| `gx` | Open the link under the cursor |
| `gt` `gT` | Next tab, previous tab |
| Ctrl+O Tab | Back and forward (Wye's `go-back` and `go-forward`) |
| Ctrl+E Ctrl+Y | Scroll down and up |
| `]d` `[d` `]c` `[c` | Next and previous problem; next and previous git change |
| Ctrl+W `s` `v` `w` `c` `o` | Split down, split right, next pane, close the tab, close the others |

### Vim: Insert, Replace and Visual modes

Insert mode types as Wye does, with completion, closing brackets and tags, snippets and
predictions. Escape or Ctrl+C go back to Normal mode, which then puts the cursor on the last
character typed; with the completion menu open, the same press closes it. Ctrl+O runs one Normal mode command, Ctrl+R followed by a register name puts
the register, Ctrl+W deletes the word before the cursor and Ctrl+U the line before it.

In Replace mode characters typed replace those under the cursor and are added at the end of a
line; Backspace moves back and Enter starts a new line. Delete and the arrow keys do what they
do outside modal editing.

Visual mode takes the motions and text objects above, then `d` `x` `c` `s` `y` `>` `<` `~`
`u` `U` `J` `gJ` `g~` `gu` `gU` `gc` `r` `p` `P`; `D` `X` `Y` `C` `S` `R` on whole lines (in a
block, `D` `X` and `C` to the end of each line); `o` to go to the other end; `I` and `A` in a
block to insert on every line; `:` for the command line with `'<,'>`; and `v` `V` Ctrl+V to
change its kind. Text
selected with the mouse, or by a Wye command, is Visual mode.

### Vim: the command line

| Command | |
| --- | --- |
| `:N` | Go to line N |
| `:[range]s/pattern/replacement/[gi]` | Replace; any delimiter; an empty pattern is the last search; `:s/^/# /` inserts at the start of lines |
| `:[range]d [x]`, `:[range]y [x]` | Delete, yank lines, into register `x` |
| `:[range]>`, `:[range]<`, `:[range]j` | Indent, outdent, join |
| `:[range]sort [!][i][u]` | Sort lines: reversed, ignoring case, keeping one of each |
| `:[range]normal keys` | Run Normal mode keys on each line |
| `:[range]g/pattern/command`, `:v/...` | A command on each line that matches, or does not |
| `:noh` | Clear the search highlight |
| `:reg`, `:di` | The registers, in the status bar |
| `:w` `:wa` `:up` `:q` `:qa` `:wq` `:x` `:wqa` `:xa` | Save, save all, close the tab, close all |
| `:e PATH`, `:tabe PATH` | Open a file of the project |
| `:sp [PATH]`, `:vs [PATH]` | Split down, right, and open a file there |
| `:only`, `:bn`, `:bp`, `:new`, `:enew`, `:sav`, `:format` | Wye's actions of the same meaning |

A range is `%`, `.`, `$`, a line number, a mark `'a`, `'<,'>`, with `+N` and `-N`. Up and Down
go through the history of the command line, as for `/` and `?`.

Patterns are Wye's regular expressions (see [Search](search.md)): groups are `( )` and
alternatives `|` as written, not `\( \)`. `\<` and `\>` are word boundaries. Without a capital
letter in it, a search ignores case. In a replacement, `\1`...`\9` and `&` are the groups and the
match, `\r` and `\n` a new line. With `"search": "literal"`, `/` and `?` look for the text as
written.

### Helix

| Normal mode | |
| --- | --- |
| `h` `j` `k` `l`, arrows | Move each selection's cursor (in Select mode `v`, extend it) |
| `w` `W` `b` `B` `e` `E` | Select to the next word's start, the previous, the end |
| `f` `t` `F` `T`, Alt+`.` | Select to a character; repeat the last |
| `x` `X` Alt+`x` | Select the line, and the next with each press; the whole lines |
| `%` | Select everything |
| `;` Alt+`;` Alt+`:` | Collapse to the cursor; flip the ends; make the cursor the end |
| `,` Alt+`,` | Keep only the primary selection; remove it |
| `C` Alt+`C` | Add a cursor on the line below, above |
| `(` `)` | Make the previous, next selection the primary one |
| `_` | Trim spaces at both ends of the selections |
| Alt+`s` | Split the selections into lines |
| Alt+`o` Alt+`i` | Expand to the syntax node around, shrink back |
| `s` `S` `K` Alt+`K` | Select matches inside, split on matches, keep the selections that match, remove them |
| `/` `?` `n` `N` `*` | Search; the selection as the pattern |
| `d` `c` Alt+`d` Alt+`c` | Delete, change; without yanking |
| `y` `p` `P` `R` | Yank, put after, before, replace the selection with the register |
| `r` | Replace every character selected |
| `~` `` ` `` Alt+`` ` `` | Swap case, lowercase, uppercase |
| `>` `<` `J` | Indent, outdent, join lines |
| Ctrl+C | Comment or uncomment lines |
| Ctrl+A Ctrl+X | Add to and subtract from numbers |
| `i` `a` `I` `A` `o` `O` | Insert mode at those places |
| `u` `U` Alt+`u` Alt+`U` | Undo, redo; and the soft versions, which take back selections too |
| `v` | Select mode, in which motions extend |
| `Q` `q` | Record a macro (register `@` unless one is given), play it |
| `.` | Repeat the last change |
| `:` | The command line, as Vim's |
| Tab Ctrl+O | Forward, back |
| `"x` | A register for the next command |

| `g` (goto) | | `m` (match) | |
| --- | --- | --- | --- |
| `gg` `ge` | First line, last line | `mm` | The matching bracket |
| `gh` `gl` `gs` | Line start, end, first non-blank | `ms` | Surround the selections: `ms(` |
| `gt` `gc` `gb` | Top, middle, bottom of the view | `md` | Delete the surrounding pair: `md(` |
| `gd` `gy` `gi` `gr` | Definition, type definition, implementation, references | `mr` | Replace it: `mr("` |
| `ga` `gn` `gp` | Back, next tab, previous tab | `mi` `ma` | Select inside, around: `miw`, `ma(` |
| `g.` | The place of the last change | | |

| Space menu | |
| --- | --- |
| `f` `F` `b` | File finder, tab switcher |
| `s` `S` | Symbols of the file, of the project |
| `d` `D` | Problems |
| `a` `r` `h` `k` | Code actions, rename, references, hover |
| `/` `?` `e` | Find in project, command palette, file tree |
| `c` `C` | Comment lines, block comment |
| `y` `Y` `p` `P` `R` | Yank to, put from, replace with the system clipboard |
| `w` | The window commands below |

`z` (view): `zz` `zc` middle, `zt` top, `zb` bottom, `zj` `zk` scroll. Ctrl+W `v` `s` split,
`w` `h` `j` `k` `l` next pane, `q` close, `o` close the others. `[d` `]d` problems, `[g` `]g`
git changes, `[p` `]p` paragraphs.

## Registers

`"` is the unnamed register. `0` holds the last yank; `1` to `9` the last deletions of lines or
of more than a line, shifted at each; `-` a smaller deletion; `a` to `z` are named (`A` to `Z`
append); `.` the last text inserted, `:` the last command line, `/` the last search; `_`
throws away; `+` and `*` are the system clipboard. With `"system_clipboard": "always"` the
unnamed register is the clipboard as well, so what is yanked can be pasted in another program
and Cmd+V in Wye; `"on_yank"` copies yanks there but not deletions, and `p` reads the register;
`"never"` uses the clipboard for `+` and `*` alone. Any other name after `"` is refused, and the
keys that follow it are read as a new command.

Macros are the text of their register: `"ap` puts a macro, and `"ayy` on a line of keys makes
one. Keys that have no character are kept as Vim writes them in a register (Escape is `^[`).

## Settings

```jsonc
{
    // "off", "vim" or "helix"; default: "off"
    "modal_editing": "off",
    "modal": {
        "default_mode": "normal",            // an editor starts in "normal" or "insert" mode
        "system_clipboard": "always",        // "always", "never" or "on_yank": see Registers
        "smartcase_find": false,             // f t F T ignore case when the character typed is
                                             // lowercase; default: false
        "search": "regex",                   // / and ?: "regex" or "literal"; default: "regex"
        "substitute_global": false,          // :s replaces every match of a line without g, and
                                             // g then replaces only the first; default: false
        "relative_numbers_in_normal": false, // relative line numbers except in Insert mode;
                                             // default: false
        "highlight_yank_ms": 200,            // how long the text yanked is highlighted, 0 to
                                             // 2000 milliseconds; 0 for not at all; default: 200
        // The cursor of each mode: "bar", "block", "underline" or "hollow". Visual is also
        // Helix's Select mode; operator is Vim's Operator-pending mode.
        "cursor": {
            "normal": "block",
            "insert": "bar",
            "visual": "block",
            "replace": "underline",
            "operator": "underline"
        },
        // Outside macOS, where Cmd is Ctrl: the Ctrl keys the modes use (Ctrl+V, Ctrl+R,
        // Ctrl+O, Ctrl+D...) are theirs rather than Wye's. On macOS the modes always have them,
        // and never a Cmd key. Default: true
        "ctrl_keys": true
    }
}
```

The settings apply at once to every tab. Changing `modal_editing` from one flavour to the other
puts every tab back in its first mode.

## Limits

- Not every command of Vim or Helix is there; a key that means nothing in a mode goes to Wye's
  keymap. Missing in Vim, among others: global marks (`A` to `Z`), `:s` with `c` (confirm),
  `gq` and `=`, `Ctrl+V` with `$`, the `:set` command and options, `:w PATH` (Save As does it),
  abbreviations and mappings, folds by `zf`, `zR`, `zM`. In Helix: the picker's own keys,
  `Alt+-` and `Alt+_` (merging selections), register `#`, tree-sitter text objects other than
  the function, and `:` commands other than Vim's above.
- Movements count characters as code points, not grapheme clusters: a letter written with a
  combining accent takes two `l` presses.
- Patterns are Wye's regular expressions, not Vim's: see above. There is no `\v`, `\zs` or `\{n}`.
- In Vim, `.` repeats the last change made from Normal mode: a change made in Visual mode is
  not repeated, where Vim repeats it on as much text.
- What a completion, a snippet or an edit prediction inserts is part of the change Insert mode
  made, but it is not recorded in a macro or repeated by `.` as a key would be: the keys that
  were typed are.
- Backspace in Replace mode moves back without putting the old character back.
- `za`, `zc` and `zo` all toggle the fold at the cursor. Helix's Ctrl+W `h` `j` `k` `l` go to
  the next pane whatever the direction, and Vim's Ctrl+W `c` closes the tab, not the pane.
- One key press plays back at most 200 000 keys: a macro that calls itself twice stops with a
  message, where Vim would go on until a motion fails.
- A macro does not stop when a motion fails, as in Vim: `qaxjq` with a count runs to its end.
- The modes do not apply to notebooks, the review, comparisons or the fields of the window.
- What is drawn (the cursor's shape, the highlight, the status bar) is checked by the
  application tests through queries, not by pictures, and mutation testing does not reach
  `src/app/modal_editing.c`.
