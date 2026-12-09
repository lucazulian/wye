# Phase 5: syntax

Wye understands the structure of what it edits: syntax trees built with tree-sitter, kept
current as the text changes, and used for colors, folding, indentation, the outline and
selection by syntax node. Code lives in `src/language`, with queries in `queries/` and vendored
grammars in `third_party/`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): highlighting stays correct while typing in a
50,000-line file, with no dropped frames.

**Met.** Measured with `build/release/wye --bench 8 --bench-type FILE` on a generated 50,000-line
C file (0.9 MB, 9,100 functions), typing one character per frame in the middle of it, at 120 Hz,
on a machine that was not idle (load average 7 to 13 on 10 cores), four runs:

| | |
| --- | --- |
| Frame time | mean 1.8-2.1 ms, p99 5.5 ms, max 5.9-8.5 ms |
| Frames over the 8 ms budget | one in about 3,800; as many without any parsing in the frame |
| Frames presented | about 98% of display refreshes |
| Keystrokes whose surroundings were parsed in their own frame | all of about 4,000 |
| The tree after every edit | equal to a fresh parse (tests and fuzzing) |

- tree-sitter needs longer than a frame for the whole of such a file, and more while a
  statement is half typed. So the whole is parsed in the background, and the place being typed
  in at once, on its own ("spots", below). That takes 0.2 to 0.6 ms.
- Compared on every keystroke of a typed statement with a fresh parse of the whole file, 60
  lines of screen: C differs on 1 keystroke of 52 (it was 26), Python, JSON, Rust, Lua, Haskell
  and TOML on none. What differs is mostly text that is not valid yet, which can be
  understood in more than one way.
- What a keystroke does to the rest of the file waits for the background parse: after `/*`
  everything below becomes a comment a moment later, and turns back a moment after `*/`.
- Scrolling the same file with highlighting: mean 1.8 ms, max 5.6 ms.

## Using it

| Keys | Action |
| --- | --- |
| Cmd+Shift+O | Go to a symbol of the file, in a picker |
| Cmd+Shift+B | The outline panel (View > Outline Panel): show it and move there, or back |
| Up, Down, Enter in the outline panel | Choose a symbol; Enter takes the cursor to it |
| Typing, Backspace, Escape in the outline panel | Filter the symbols; Escape clears, then leaves |
| Alt+Up, Alt+Down | Grow, shrink the selection by syntax node |

- **Outline panel.** The symbols of the file in the active tab, indented by nesting, with
  line numbers. The selection follows the cursor, and a bar marks the symbol the cursor is
  in. A click takes the cursor to a symbol; a double click also returns to the text. Its
  place is set like the other panels', as `"outline"` in `panels`.
- **Breadcrumbs.** Under the tab bar: the file's path, then the symbols around the cursor,
  outermost first. A click on the path selects the file in the file tree; a click on a
  symbol goes to it. Setting `breadcrumbs`.
- **Sticky lines.** When the text is scrolled, the first line of each scope around the top
  line stays at the top of the view, five at most. A click on one goes to it. Setting
  `sticky_scroll`.

## What is in

| Plan item | State |
| --- | --- |
| Grammars compiled into the executable | C, C++, Rust, JavaScript, TypeScript, Python, Elixir, Erlang, Lua, Haskell, OCaml, Lean, Go (and go.mod), Zig, Ruby, R, Clojure, Gleam, Roc, Bash, CSS, Dockerfile, Makefile, JSON, YAML, TOML, Markdown, LaTeX, SQL, tree-sitter queries (`.scm`) |
| Grammars loaded as libraries | `registry_load_dir`: a shared library plus queries per language |
| Background parsing on a snapshot | Yes, on the thread pool, from a rope snapshot and a copy of the tree |
| Incremental reparse on every edit | Yes, from the buffer's text-edit log |
| Query-based highlighting mapped to theme colors | 20 styles, 19 theme colors, bold and italic faces |
| Language injections | Nested up to three levels, single or combined ranges |
| Indentation and folding from queries | `indents.scm`, `folds.scm` |
| File outline | `outline.scm`, shown in a picker (Cmd+Shift+O), in the outline panel, in the breadcrumbs and as sticky lines |
| Syntax-aware selection | Alt+Up grows, Alt+Down shrinks |
| Language registry with per-language settings | By extension or file name; `"languages"` in settings.json |

## Design

**Registry** (`language.c`). A `Language` is a name, the extensions and file names it claims,
a tree-sitter grammar, five compiled queries (highlights, injections, folds, indents, outline)
and its settings. A name with something added still counts: `Dockerfile.dev`. A language may
have no grammar and only settings. Later registrations win, so a loaded grammar can replace a built-in one.
Queries are compiled the first time a language is used: compiling all eleven at start-up
would take about 170 ms. Two languages build on another's highlight query, C++ on C and
TypeScript on JavaScript.

**Queries are the only language-specific part.** Colors, folds, indentation, outline and
injections are all tree-sitter queries; no C code knows about C. Predicates are compiled once:
`#eq?`, `#match?` (with Wye's own regular expression engine), `#any-of?`, their `not-` forms,
and `#set! injection.language`. Highlight queries come from the grammar repositories; where
several patterns capture the same node the later one wins, as those queries are written.
JSON's upstream query assumes the opposite, so Wye carries its own
(`queries/json/highlights.scm`). SQL's upstream query is followed by a few patterns of Wye's
(`queries/sql/highlights.scm`: the `$$` around function bodies, `NULL` as a value). Capture
names of older nvim-treesitter queries, `@storageclass`, `@type.qualifier` and `@parameter`,
count as keyword, keyword and variable. Folds, indents and outlines are Wye's. So are the
highlights of tree-sitter's own query language (`queries/query/`), whose upstream query is
written for Neovim; its outline lists one item per top-level pattern.

**Syntax** (`syntax.c`) is the tree of one buffer, shared by all its views.

1. *Following edits.* The buffer logs every elementary text change (extended in this phase
   with the columns tree-sitter wants). `syntax_update` replays the entries it has not seen as
   `ts_tree_edit` calls. That alone keeps every node at the right place in the text, so colors
   move with the characters before any parsing happens. Local edits, remote edits and undo all
   arrive this way.
2. *Reparsing.* While recent reparses have been quick (under 3.2 ms), the next one runs on
   the spot with a 3.6 ms budget, through tree-sitter's progress callback. If it fits, the
   frame that shows the character has the right colors. If it does not, the work goes to the
   thread pool with a rope snapshot and copies of the trees; the result is shifted by the
   edits made meanwhile and installed, and reparses stay in the background until they are
   quick again, so no frame pays for an attempt that fails. The first parse of a file always
   runs in the background, so opening is never blocked by it.
   *Spots.* Meanwhile the surroundings of each edit are parsed on the spot: the nodes next to
   it and, of every large node around them, only the beginning and the end (`namespace x {` and
   `}`, `[` and `]`). The rest is left out with tree-sitter's included ranges, so a few kilobytes
   are read in the context they have in the file. Their colors cover those of the old tree
   until the new one arrives. Folding, brackets and indentation do not use spots.
3. *Injections.* After the root tree, the injections query finds ranges written in another
   language; each becomes a layer with its own tree. A layer can hold layers in turn, three
   deep: Markdown, a JavaScript code block in it, JSON in a tagged template in that. A
   pattern marked `injection.combined` puts all its matches into one tree with several
   ranges, and painting is clipped to those ranges so the text between them keeps the colors
   of the language around it.
4. *Layers are incremental.* An edit marks the layers it touches. On reparse a layer nobody
   touched is reused as it is, and a touched one is reparsed from its old tree. In a Markdown
   file with 120 layers, typing in one code block parses one layer per keystroke.
5. *Reading.* tree-sitter reads the rope chunk by chunk through `rope_chunk_at`; the text is
   never flattened.

**Highlighting** returns one style per byte for a range. The view asks only for the bytes on
screen (about 8 KB, 0.8 ms). Captures are painted outer nodes first, then inner, and on one
node earlier patterns first; layers paint over the document.

**Fonts.** Markdown emphasis is drawn in italic, strong text and titles in bold. The font
module looks for the bold and italic faces of the primary font in the same collection file
(Menlo.ttc holds all four) or in sibling files named the usual way, and falls back to the
regular face when there are none.

**Brackets.** The matching bracket comes from the tree: the partner is the matching token of
the same node, and a bracket inside a string or a comment is not a bracket. Where the tree is
stale or has an error around the bracket, the editor counts brackets in the text as before.

**Editor integration.** A new line inside a block is indented one level deeper than the line
where the innermost `@indent` node around the cursor starts, which is right where the current
line's own indentation is not (after a wrapped call, for instance). Folding uses the `@fold`
node that starts on the cursor's line and leaves a closing bracket visible. Both fall back to
the indentation heuristics of phase 3 when there is no tree.

## Adding a language

Compiled in: add the generated `parser.c` (and `scanner.c`) under `third_party/` through
`tools/fetch_grammars.py`, the sources and queries to `CMakeLists.txt`, and one line to the
`k_builtin` table in `language.c`.

Without recompiling: put a folder in `<config>/grammars/`:

```
grammars/zig/
  language.json      { "name": "zig", "extensions": ["zig"], "indent_width": 4,
                       "line_comment": "//" }
  zig.dylib          exports tree_sitter_zig()   (zig.so on Linux)
  queries/highlights.scm, folds.scm, indents.scm, outline.scm, injections.scm
```

Per-language settings, in `settings.json`:

```jsonc
{ "languages": { "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false } } }
```

## Third-party code

`third_party/` holds the tree-sitter runtime (v0.27.2) and thirty-three grammars, each at a pinned
commit with its licence (MIT; Apache 2.0 for Elixir, Erlang, Gleam and tree-sitter queries, CC0 for Clojure). They are vendored so the headless build needs no network
and no system tree-sitter, whose version on Linux distributions is too old for these grammars.
They are compiled without Wye's warning flags.

The price is size: 330 MB of generated C in the repository (Lean 49 MB, SQL 47, OCaml 45,
LaTeX 44, C++ 25, Haskell 20, Ruby 15, Elixir 12; a twentieth of that or so once compressed by git), a 36 MB executable, and a first build that takes noticeably longer. If that is
too much, any grammar can be dropped from `CMakeLists.txt` and the `k_builtin` table and
installed as a shared library instead.

## Verification

- `make test`: 150 tests under ASan + UBSan and TSan. For this phase: highlighting checked
  style by style in all eleven languages, with a sample of each that must parse without
  errors, fold, indent and produce an outline; every built-in query compiles; Markdown with
  C and Python code blocks; folds, indentation parents, outline with nesting, selection
  growing to the whole file; a grammar loaded from a shared library built by the test build;
  Wye's own sources parsed without errors.
- **Incremental equals full.** After random valid edits, local and remote, with undo and
  redo and edits piling up between parses, the maintained tree must print the same as a
  fresh parse of the text. Also after typing a statement one character at a time, and after
  background parses overtaken by new edits.
- **Layers.** Reuse is counted: ten keystrokes in one of 120 layers parse at most ten layers.
  Combined injections are tested with a grammar loaded with its own injection query (the gap
  between two ranges keeps its color), nesting with Markdown, JavaScript and JSON.
- **Spots.** With the background parse held back, a whole statement is typed in the middle of
  a large file (C, a header with a guard, C++, Python, JSON, Markdown) and must be colored as
  by a fresh parse; then 400 random edits, with guard bytes around the colors.
- **Brackets.** Pairs across a string that contains brackets; brackets inside strings and
  comments report no partner; a stale tree gives no answer rather than a wrong one.
- `fuzz_syntax`: random edits to C and Markdown; equality with a fresh parse whenever the
  text has no syntax errors, and highlighting checked against guard bytes. 60 s, no failures.
- `make smoke` opens a C file, uses the outline, grows the selection and types a line inside
  a block; it also opens the outline panel, filters it and jumps to a function.
- `syntax_sql_colors_folds_and_outline`: a PostgreSQL script with a table, an index, a
  materialized view and a PL/pgSQL function in `$$` parses without errors; keywords in either
  case, both kinds of comment, strings, numbers, types, `$$`, `$1` and `NULL` get their colors;
  the table and the function fold, the outline lists the four objects by name and not the
  tables they refer to; a new line among the columns is indented.
- `syntax_outline_enclosing`: the chain of items around an offset, outermost first, in a
  Python class with methods. Screenshots of the panel, the breadcrumbs and two sticky lines
  were inspected.
- Screenshots were inspected: C, and a Markdown file with italic and bold text and code
  blocks in JavaScript (with JSON inside a template), Rust and C++.

One caveat about the equality tests: with syntax errors in the text, tree-sitter's error
recovery can give a different tree incrementally than from scratch. That is its documented
behaviour, not a defect of the edit plumbing, so equality is only required of valid text.

## Limits

- LaTeX (`.tex`, `.sty`, `.cls`, `.ltx`, `.dtx`): colors, folds for sections and environments,
  an outline of the sectioning commands, `%` for Toggle Comment, texlab as its language server
  (phase 6), and a run mark beside `\documentclass` that builds with `latexmk -pdf` in the dock.
  A new line inside an environment is indented, but `\end{...}` typed on it is not moved back:
  texlab's formatter does that. BibTeX files (`.bib`) are not highlighted. There is no PDF
  viewer and no SyncTeX. texlab was not run where this was written.
- SQL (`.sql`, `.psql`, `.pgsql`), with tree-sitter-sql, which reads PostgreSQL and several
  other dialects: colors, folds for statements, column lists, CTEs, subqueries and function
  bodies, an outline of the `CREATE` statements by the name of what they define (tables, views,
  functions, procedures, named indexes, types, sequences, triggers, policies, schemas, databases,
  roles), `--` and `/* */` for Toggle Comment. No language server. A function's `$$` body is
  parsed as SQL statements, so PL/pgSQL's own (`IF`, `LOOP`, `RAISE`, `x := 2`) are not
  understood: part of the body loses its colors and, with a loop, the whole function does and
  drops out of the outline; the statements after it are read normally again. `DO $$ ... $$`
  blocks are not understood either. Inside a body, a new line keeps the indentation of the line
  above. The grammar's scanner (in 0.3.13 and in its repository today) leaks about 1 KB each
  time it meets the closing `$$` of a body where a value is expected, as while a statement in
  the body is half typed; it is not patched here, since `third_party/` is not edited by hand.
- In a very large file, a string or comment left open recolors the rest of the file in the
  background; the keystroke that closes it is colored then too. Typing inside a single
  string or comment of more than 32 KB is colored in the background.
- The outline panel, the breadcrumbs and the sticky lines come from the outline query only,
  not from a language server's symbols. A breadcrumb does not list the siblings of its
  symbol. Breadcrumbs and sticky lines are not shown in a multibuffer.
- TSX is not included (the grammar is another 9 MB); `.tsx` files open as plain text.
- Languages that the injection queries name but Wye does not have (regular expressions,
  JSDoc, HTML, LaTeX) are left in the colors of the language around them.
- Elixir: HEEx templates (`~H`, `.heex`) and regular expressions inside sigils are shown as
  strings. A new line after the last one-line clause of a `case` is indented one level too
  deep. Erlang: each clause of a function is an outline entry, and after the final `.` a new
  line keeps the indentation of the line above.
- Lean's syntax can be extended by any program, which no fixed grammar follows: 220 of 300
  files of Lean's own sources have places it does not understand. Those lose their colors
  and the rest keeps them; the language server fills in names. Against real sources of the
  others: no errors in 300 Lua and 39 Haskell files, 6 in 501 OCaml ones (most of them tests
  of syntax errors).
- Against real sources: no errors in 600 Go, 599 Ruby and 50 go.mod files. The Zig grammar is
  older than Zig 0.17: 32 of 400 files of its library have places it does not understand. Some
  generated Makefiles and Tailwind's additions to CSS do too. Roc changes often; its grammar
  follows the new syntax. SCSS and Less are not included.
- The `#offset!` directive and `injection.include-children` are ignored.
- Comments are not set in italic; only Markdown emphasis, strong text and titles use the
  font variants. A font given in `settings.json` gets variants only if its files are named
  the usual way.
- Colors that need the meaning of a name come from a language server, since
  [phase 6](phase-6-lsp.md).
- On Linux the headless modules are tested on Ubuntu 24.04 (arm64, clang and gcc). The
  application was first run there in phase 6, on Debian 13 in a container with a virtual
  display and software rendering; never yet on a real desktop.
