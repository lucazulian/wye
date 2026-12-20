# HTML tags and Emmet

In HTML, XML and JSX, Wye writes the closing tag of a tag being typed and renames the two tags
of an element together. In HTML, JSX and stylesheets it expands Emmet abbreviations.

The languages: HTML, and the files that hold HTML (Vue, Svelte, Astro, PHP, ERB, HEEx); XML
(and SVG, plists and the other XML formats, see [Languages](languages.md)); JSX in `javascript`
and `tsx` files; CSS, SCSS and Less for Emmet's property abbreviations.

## Using it

**Closing tags.** Typing the `>` of an opening tag writes its closing tag after the cursor:
`<div>` becomes `<div>|</div>`, the cursor between the two. Nothing is written after a void
element of HTML (`<br>`, `<img>`, `<input>`...), a self-closing tag (`<x/>`), a closing tag, a
comment, a doctype, a processing instruction, a `>` inside a quoted attribute value or a JSX
`{expression}`, an arrow `=>`, a comparison or a TypeScript generic in JSX code, or when the
same closing tag is already right after the cursor. In JSX, a fragment `<>` gets `</>`. XML has
no void elements: every tag that is not self-closing gets its closing tag.

**Renaming tags together.** While the cursor is in a tag's name, the tag it pairs with is
renamed as you type, delete or paste in the name: put the cursor in `div` of `<div>` and type
`section`, and `</div>` becomes `</section>`. Either tag of the pair can be edited. A space
after the name (the start of an attribute) ends it, and the pair is left alone. The pair is
found by counting the tags of the same name around it, skipping comments, quoted values, JSX
expressions and the contents of `<script>` and `<style>`.

**Selecting an element.** Selection > Expand Selection To > Tag (`expand-selection-to-tag`)
selects the content of the element around the selection, then the whole element with its
tags, then the content of the element outside, and so on. It skips the same things as the
renaming of tags. With no element around, the status bar says so; in a language without tags,
it says that too.

**Emmet.** An abbreviation before the cursor becomes the markup it stands for, with tab stops
to fill in: Tab and Shift+Tab go from one to the next, as in a snippet.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `emmet-expand` | | Edit > Expand Emmet Abbreviation | Expand the abbreviation before the cursor |
| `emmet-expand-or-tab` | Tab (context `emmet`) | | The same, when Tab is to expand (see below) |

Tab expands only what is plainly an abbreviation, so that it still indents elsewhere: in
markup, an abbreviation with an operator (`.` `#` `>` `+` `*` `[` `{` `(` `^` `!` `:` `$` `@`)
or the name of an HTML element on its own (`div`, `ul`, `table`...); in JSX, one with an
operator (a word in code is more often a name than a tag); in a stylesheet, an abbreviation at
the start of a declaration. Not while a snippet's tab stops are being filled in, nor while the
completion menu is open. `emmet-expand` expands any valid abbreviation, a word of your own
included (`widget` gives `<widget></widget>`).

What an abbreviation can say, in HTML and JSX:

| Abbreviation | Gives |
| --- | --- |
| `div#main.box.wide` | `<div id="main" class="box wide"></div>` |
| `ul>li*3` | a list of three items, each on its line |
| `h1+p` | two elements one after the other |
| `div>p>span^p` | `^` climbs back up a level |
| `(header>nav)+main` | groups |
| `li.item$*3`, `li.item$$@3*2` | numbers: `$` 1, 2, 3; `$$` padded; `@3` from 3; `@-` backwards |
| `a[href="x" target]` | attributes; an empty one is a tab stop |
| `p{Some text}` | text |
| `.box` | an element with the tag its parent implies (`div`; `li` in a list, `td` in a row...) |
| `!` | an HTML5 document |
| `a`, `img`, `link:css`, `input:email`... | common elements with their attributes |

In JSX, `class` is written `className` and `for` `htmlFor`, and void elements close with ` />`.
In a stylesheet, property abbreviations with their values: `m10` (`margin: 10px;`), `p10-20`,
`w100p` (`width: 100%;`), `df` (`display: flex;`), `pos:a`, `c#f00`, `fz14!` (with
`!important`), several joined with `+`. A number without a unit is in pixels; `p` is `%`, `e`
`em`, `r` `rem`, `x` `ex`.

## Settings

```jsonc
{
    // Typing the '>' of an opening tag writes its closing tag: true or false. Default: true.
    "auto_close_tags": true,
    // Editing a tag's name edits the name of the tag it pairs with: true or false.
    // Default: true.
    "linked_edits": true,
    "emmet": {
        // Tab expands an abbreviation that is plainly one: true or false. Default: true.
        // Edit > Expand Emmet Abbreviation works either way.
        "expand_with_tab": true,
    },
}
```

The Tab of Emmet is the binding `{"context": "emmet", "bindings": {"tab": "emmet-expand-or-tab"}}`
of the [keymap](keymap.md): bind another key there, or unbind it.

## Limits

- The closing tag and the rename of its pair are each an undo step of their own: undo takes the
  pair's new name back first, then what was typed.
- A tag's pair is looked for in the first megabyte around the cursor; a file larger than a
  megabyte is not watched for renames. Only the cursor's tag is renamed with one cursor; with
  several cursors nothing is closed or renamed.
- Expand Selection To > Tag looks at the half megabyte on each side of the selection: an
  element that opens or closes farther away is not found.
- Emmet: no wrapping a selection with an abbreviation, no lorem ipsum, no filters (`|c`, `|bem`)
  and no XSL, Pug or Slim; only the aliases of its table. An expansion bigger than 64 KB or of
  more than 1000 elements is refused.
- Covered by unit tests, property tests and fuzz targets of the headless modules
  (`editor/html_tags.c`, `editor/emmet.c`) and by application tests of what is typed and
  expanded. Real Vue, Svelte, Astro, PHP, ERB and HEEx files were not tried: they are read as
  HTML, so a template syntax of their own around a tag may be taken for text.
