# Languages

Wye understands a language through a tree-sitter grammar and a few query files. They give the
colors, the folds, the indentation of new lines, the outline of a file (Go to Symbol, the
outline panel, breadcrumbs, sticky lines), languages embedded in others, and the targets you
can run from the gutter. This page lists the built-in languages, explains how a file gets its
language, how to set indentation per language, and how to add a grammar of your own.

Language servers (completion, diagnostics, go to definition) are a separate layer, described in
[Language servers](language-servers.md). Languages can also come from extensions, described in
[Extensions](extensions.md).

## Built-in languages

The name in the first column is what you write under `"languages"` in the settings and what the
status bar shows. "Indent" is the language's own convention; where it is empty, the general
`indent_width` and `use_tabs` apply.

| Language | File extensions | File names | Indent | Comments |
| --- | --- | --- | --- | --- |
| `ada` | `adb ads ada` | | 3 spaces | `--` |
| `arduino` | `ino` | | 2 spaces | `//`, `/* */` |
| `asm` | `s S asm` | | | `#`, `/* */` |
| `awk` | `awk gawk mawk nawk` | | 4 spaces | `#` |
| `bash` | `sh bash zsh` | `.bashrc .bash_profile .zshrc .profile` | | `#` |
| `c` | `c h inc` | | | `//`, `/* */` |
| `caddyfile` | `caddyfile caddy` | `Caddyfile` | tabs | `#` |
| `clojure` | `clj cljs cljc cljd edn bb` | | 2 spaces | `;` |
| `cmake` | `cmake` | `CMakeLists.txt` | 2 spaces | `#`, `#[[ ]]` |
| `commonlisp` | `lisp lsp cl asd` | `.sbclrc` | 2 spaces | `;`, `#| |#` |
| `cpp` | `cc cpp cxx c++ hpp hh hxx h++ cppm ixx ccm cxxm c++m mpp ipp tpp txx inl` | | | `//`, `/* */` |
| `csharp` | `cs csx` | | 4 spaces | `//`, `/* */` |
| `css` | `css` | | 2 spaces | `/* */` |
| `csv` | `csv` | | | none |
| `diff` | `diff patch` | | | none |
| `dockerfile` | `dockerfile docker` | `Dockerfile Containerfile` | | `#` |
| `dotenv` | `env` | `.env` | | `#` |
| `dtd` | `dtd ent` | | 2 spaces | `<!-- -->` |
| `elisp` | `el` | `.emacs _emacs Cask Eask` | 2 spaces | `;` |
| `elixir` | `ex exs` | `mix.lock` | 2 spaces | `#` |
| `elm` | `elm` | | 4 spaces | `--`, `{- -}` |
| `erlang` | `erl hrl escript` | | 4 spaces | `%` |
| `fsharp` | `fs fsx` | | 4 spaces | `//`, `(* *)` |
| `fsharp_signature` | `fsi` | | 4 spaces | `//`, `(* *)` |
| `gitcommit` | | `COMMIT_EDITMSG MERGE_MSG TAG_EDITMSG SQUASH_MSG` | | `#` |
| `gleam` | `gleam` | | 2 spaces | `//` |
| `go` | `go` | | tabs | `//`, `/* */` |
| `gomod` | | `go.mod` | tabs | `//` |
| `graphql` | `graphql graphqls gql` | | 2 spaces | `#` |
| `haskell` | `hs lhs hsc` | | 2 spaces | `--`, `{- -}` |
| `hcl` | `hcl nomad` | `.terraformrc terraform.rc` | 2 spaces | `#`, `/* */` |
| `html` | `html htm xhtml` | | 2 spaces | `<!-- -->` |
| `ini` | `ini cfg` | `.editorconfig .gitconfig .gitmodules .npmrc .flake8 .pylintrc .coveragerc` | | `;` |
| `java` | `java` | | 4 spaces | `//`, `/* */` |
| `javascript` | `js mjs cjs jsx` | | 2 spaces | `//`, `/* */` |
| `json` | `json` | | | none |
| `jsonc` | `jsonc code-workspace` | `jsconfig.json devcontainer.json .eslintrc.json .swcrc` | | `//`, `/* */` |
| `jsonl` | `jsonl ndjson` | | | none |
| `julia` | `jl` | | 4 spaces | `#`, `#= =#` |
| `kotlin` | `kt kts` | | 4 spaces | `//`, `/* */` |
| `latex` | `tex sty cls ltx dtx` | | | `%` |
| `lean` | `lean` | | 2 spaces | `--`, `/- -/` |
| `less` | `less` | | 2 spaces | `//`, `/* */` |
| `lisp` | `ss sls sld sps fnl hy lfe arc sexp` | | 2 spaces | `;`, `#| |#` |
| `lua` | `lua rockspec luau` | `.luacheckrc` | 4 spaces | `--`, `--[[ ]]` |
| `makefile` | `mk make` | `Makefile makefile GNUmakefile` | tabs, 8 columns | `#` |
| `markdown` | `md markdown livemd` | | | `<!-- -->` |
| `nim` | `nim nims nimble` | | 2 spaces | `#`, `#[ ]#` |
| `nix` | `nix` | | 2 spaces | `#`, `/* */` |
| `objc` | `m mm` | | | `//`, `/* */` |
| `ocaml` | `ml` | `.ocamlinit` | 2 spaces | `(* *)` |
| `ocaml_interface` | `mli` | | 2 spaces | `(* *)` |
| `openscad` | `scad` | | 4 spaces | `//`, `/* */` |
| `pio` | `pio` | | 4 spaces | `;`, `/* */` |
| `php` | `php phtml php3 php4 php5 php7 phps` | | 4 spaces | `//`, `/* */` |
| `po` | `po pot` | | | `#` |
| `perl` | `pl pm t pod psgi PL` | `cpanfile` | 4 spaces | `#` |
| `prolog` | `pro prolog` | | 4 spaces | `%`, `/* */` |
| `proto` | `proto` | | 2 spaces | `//`, `/* */` |
| `python` | `py pyi` | | 4 spaces | `#` |
| `query` | `scm` | | 2 spaces | `;` |
| `r` | `r R` | `.Rprofile` | 2 spaces | `#` |
| `racket` | `rkt rktl rktd scrbl` | | 2 spaces | `;`, `#| |#` |
| `roc` | `roc` | | 4 spaces | `#` |
| `ruby` | `rb rake gemspec ru podspec` | `Gemfile Rakefile Guardfile Vagrantfile Podfile Brewfile .irbrc .pryrc` | 2 spaces | `#` |
| `rust` | `rs` | | 4 spaces | `//`, `/* */` |
| `scala` | `scala sc sbt` | | 2 spaces | `//`, `/* */` |
| `scss` | `scss` | | 2 spaces | `//`, `/* */` |
| `sql` | `sql psql pgsql` | | | `--`, `/* */` |
| `step` | `step stp p21 ifc` | | | `/* */` |
| `stl` | `stl` | | | none |
| `swift` | `swift` | | 4 spaces | `//`, `/* */` |
| `terraform` | `tf tfvars` | | 2 spaces | `#`, `/* */` |
| `toml` | `toml` | `Cargo.lock uv.lock poetry.lock pdm.lock` | | `#` |
| `tsv` | `tsv` | | | none |
| `tsx` | `tsx` | | 2 spaces | `//`, `/* */` |
| `typescript` | `ts mts cts` | | 2 spaces | `//`, `/* */` |
| `xml` | `xml xsd xsl xslt svg plist rss atom xaml axaml csproj fsproj vbproj vcxproj proj shproj projitems sqlproj props targets slnx nuspec pubxml runsettings ruleset resx wsdl xib storyboard` | `pom.xml app.config App.config web.config Web.config nuget.config NuGet.config NuGet.Config packages.config` | 2 spaces | `<!-- -->` |
| `yaml` | `yml yaml` | | 2 spaces | `#` |
| `zig` | `zig zon` | | 4 spaces | `//` |

C++ (`cpp`) also covers module units (`cppm`, `ixx`, `ccm`, `cxxm`, `c++m`, `mpp`), the files
that hold the bodies of templates (`ipp`, `tpp`, `txx`, `inl`).
`arduino` is an Arduino sketch (`.ino`): C++, read with C++'s grammar, folded, indented and
outlined as C++, with C++'s colors and, over them, the objects the Arduino core and its
libraries give every sketch (`Serial`, `Wire`, `SPI`, `EEPROM`...) as constants; the core's
constants (`HIGH`, `OUTPUT`, `LED_BUILTIN`, `A0`) are in capitals, colored as constants
like any such name in C++.
`query` is tree-sitter's own query language, for editing `.scm` files like the ones below.
`tsx` is TypeScript with JSX, a grammar of its own; JSX elements are colored in `.tsx` and
`.jsx` files alike: lower-case tags as tags, components as types, attributes as attributes.
SCSS's and Less's colors add to CSS's. In HTML, `<script>` is JavaScript and `<style>` is CSS,
and the outline lists headings, by their text, and elements with an `id`. Code blocks marked
`html` in Markdown are colored too.
In XML, the outline lists the elements that have an `id`, `xml:id` or `name` attribute, by its
value, nested as in the document; an internal DTD subset is colored too. A DTD file on its own
(`dtd`) is colored the same way, and its outline lists the elements, attribute lists, entities
and notations it declares. The files of .NET's build are XML too: MSBuild projects (`.csproj`,
`.fsproj`, `.vbproj`, `.vcxproj`, `Directory.Build.props`...), solutions in the XML format
(`.slnx`), NuGet's `.nuspec` and `nuget.config`, and the applications' `app.config` and
`web.config`.
In Racket, which list is a definition is told by its first symbol: the outline lists `define`
forms, `struct` and modules, by the name they define, with what a module defines under it. A
macro the file defines (`define-syntax`, `define-syntax-rule`, `define-simple-macro` and the
like) is colored as a keyword wherever it heads a list in that file.
In PHP, the text outside `<?php ... ?>` is HTML, colored as HTML with its scripts and styles,
and a heredoc or nowdoc whose label names a language (`<<<SQL`, `<<<HTML`) is colored as that
language. The outline lists namespaces, classes, interfaces, traits, enums and their cases,
functions, methods, constants and properties.
Java, Kotlin, C#, Swift, Objective-C, F#, Julia, Nim, Elm, Ada and Protocol Buffers are colored
by their grammars' own queries; Objective-C's add to C's. Their outlines list the declarations
by name: namespaces, modules and packages, classes, structs, interfaces, protocols, records,
enums and their cases, functions and methods, constructors, and the properties and fields
that classes declare (in Kotlin and Swift, the properties; in Protocol Buffers, messages,
enums, services and their methods). An Objective-C method is listed by the first part of its
selector (`greet` for `greet:times:`).
F# signature files (`.fsi`) are `fsharp_signature`, a grammar of their own; F#'s queries do not
fit it, so they are colored, folded and outlined by Wye's own queries, with F#'s colors: the
outline lists namespaces, modules, types, exceptions, values (`val`) and the members of types.
Scala is colored by its grammar's own query, Scala 2 and Scala 3 alike, with or without
braces; the outline lists classes, objects, traits, enums, types, methods, and the values of
a class or of the file. In GraphQL, the outline lists the schema, types, interfaces, inputs,
enums, unions, scalars and directives, the fields of each type under it, and the queries,
mutations, subscriptions and fragments by name.
`hcl` is HashiCorp's configuration language (Nomad, Packer, Vault). It colors the type of a
block, attributes and object keys, functions, strings with their `${...}` and `%{...}`
templates, and heredocs; a block, an object, a list or a heredoc folds. The outline lists
the blocks, by their last label (`"web"` in `job "web"`) or, without labels, by their type,
and the attributes at the top of the file. `terraform` is HCL with Terraform's colors over
it: the kinds of top-level block (`resource`, `variable`, `module`...) and the
meta-arguments (`count`, `for_each`, `lifecycle`...) as keywords, the type of a resource or
data source as a type, and `var`, `local`, `module`, `data`, `each`... as constants. A
`.tfvars` file is `terraform` too, and is given to terraform-ls as variable definitions.
`openscad` is OpenSCAD's language: modules, functions, the built-in modules (`cube`,
`translate`, `difference`...), special variables (`$fn`) and `include <...>` are colored by
its grammar's own query, and the outline lists the modules, the functions and the variables
of the file (the ones the Customizer shows).
`pio` is the assembly of the PIO blocks (programmable I/O) of the RP2040 and RP2350, the
chips of the Raspberry Pi Pico, as `pioasm` reads it. It is colored by its grammar's own
query: instructions, directives (`.program`, `.define`, `.wrap`), labels, delays and
side-sets; the code of a `% c-sdk { ... %}` block is colored as C, and that of a
`% python { ... %}` block as Python. The outline lists the programs, the `.define`s, the
labels and the code blocks, one after the other: a program's labels are not under it.
`stl` is the text form of STL, the 3D models exported for printing (`solid`, `facet normal`,
`outer loop`, `vertex`...). Each line is read as a command of Bash's grammar: the keywords
and the numbers are colored, the name of a solid too, and the outline lists the solids by
name. Its preview is the model in three dimensions, and a file in the binary form of STL
opens as the model: see [3D models](3d-models.md).
`step` is the text of ISO 10303-21, in which CAD programs exchange models (`.step`, `.stp`,
`.p21`) and buildings are described (`.ifc`): a header, then one instance per line, as
`#12=CARTESIAN_POINT('',(0.,0.,1.));`. The number of an instance, the numbers that name
other instances (`#12`), the names of entities, strings, numbers, enumerations (`.T.`), the
values left out (`$`, `*`), comments and the keywords of the sections are colored. The
`HEADER` and `DATA` sections fold. The outline lists the two sections, the entries of the
header, a model's products (`PRODUCT`) by their name, and a building's project, sites,
buildings and storeys by theirs. The model is not drawn: unlike an STL file, a STEP file is
text alone here.
`caddyfile` is the configuration of the Caddy web server: `Caddyfile`, a name with something
added (`Caddyfile.prod`), or a name that ends in `.Caddyfile` (`zitadel.Caddyfile`). It is
colored by its grammar's own query: site addresses, directives, matchers (`@api`) and their
conditions, paths and network addresses, placeholders (`{host}`) and environment variables
(`{$PORT}`), strings, heredocs, durations and status codes. The global options, a block, a
matcher's block and a heredoc fold; the outline lists the sites, by their first address, the
snippets, the named routes and the named matchers. It is indented with tabs, as
`caddy fmt` writes it.
`dotenv` is a file of `KEY=value` lines, read with Bash's grammar and colored as Bash.
`ini` colors section names, keys and values, folds a section, and lists the sections in the
outline. `csv` and `tsv` color numbers, booleans and text; there is no color per column.
`po` is a catalog of translations for gettext (`.po`) or its template (`.pot`), colored by its
grammar's own query: the keywords (`msgid`, `msgstr`, `msgid_plural`, `msgctxt`), the strings
and their escapes, the plural indexes, the comments, and in them the source references
(`#:`) as strings and the flags (`#,`) as labels.
`diff` colors the lines a patch adds and removes in the theme's colors for git (`git_added`,
`git_deleted`); the outline lists each file, by its new name, and its hunks. `gitcommit` is
the message git asks for (`COMMIT_EDITMSG`): the subject, the trailers, the comments git
writes, and the diff that `git commit -v` adds, colored as a diff.
`prolog` colors a clause's head and the predicates it calls as functions, variables, atoms,
the cut and directives (`:- module(...)`); the outline lists the clauses by the name of
their head.
`perl` colors keywords, the variables with their sigils (`$x`, `@list`, `%map`; those Perl sets
by itself, such as `$_`, `@ARGV` and `%ENV`, as constants), strings, here-documents, regular
expressions, the functions Perl has built in, and POD and what follows `__END__` as comments.
Subroutines, methods, blocks, lists in brackets and braces, POD and here-documents fold; the
outline lists packages, classes, subroutines and methods.
`commonlisp` is Common Lisp, the language plain "Lisp" usually means. Which list is a special
form or a definition is told by its first symbol: `defun`, `let`, `loop`, `with-open-file` and
the like are keywords, the first symbol of any other list is colored as what it calls, and the
words of `loop` (`for`, `from`, `collect`...) and `format`'s directives (`~a`) have colors of
their own. The outline lists the top-level `defun`, `defmacro`, `defgeneric`, `defmethod`,
`defvar`, `defparameter`, `defconstant`, `defclass`, `defstruct`, `define-condition`, `deftype`
and `defpackage` forms, by the name they define.
`lisp` is the rest of the Lisp family: the dialects without a grammar of their own, Scheme
(`.ss`, `.sls`, `.sld`, `.sps`), Fennel (`.fnl`), Hy (`.hy`), LFE (`.lfe`) and Arc (`.arc`),
and plain s-expressions (`.sexp`). They are read with Scheme's grammar. Which list is a
definition or a special form is told by its first symbol, with the names these dialects share
(`define`, `def...`, `lambda`, `fn`, `let`, `if`, `cond`...); the first symbol of any other
list is colored as what it calls, and a datum commented out with `#;` is colored as a comment.
The outline lists the top-level `define...`, `def...`, `fn`, `macro`, `local`, `var` and
`global` forms, by the name they define. Common Lisp, Emacs Lisp, Clojure and Racket have
grammars of their own, above.
`elisp` is Emacs Lisp, colored by its grammar's own query: special forms, `defun` and
`defmacro` with their names and parameters, `nil`, `t` and keywords as constants, docstrings.
The outline lists the top-level `defun`, `defmacro`, `defvar`, `defconst`, `defcustom`,
`defface`, `defgroup`, `defvar-local`, the `define-...-mode` forms and the `cl-def...` forms.
`asm` is assembly, with one grammar for the assemblers of x86 (AT&T and Intel syntax), ARM,
AArch64 and RISC-V. Mnemonics are colored as functions, directives (`.globl`, `.section`) as
keywords, labels as labels and registers as constants: with their `%` in AT&T syntax, and
without it when the name is one of those architectures' usual registers (`rax`, `x0`, `sp`,
`a0`...), in lower or upper case. Comments may start with `#`, `//` or `;`, or be `/* */`. The
outline lists the labels and the constants defined with `const`, in the order of the file.
Toggle Comment writes `#`, the comment of GNU as, which `.s` and `.S` files use.
In Nix, the outline lists every attribute that is bound, in a set or a `let`, by its whole
path (`meta.platforms`), with the attributes of the set it holds under it. An attribute bound
to a function and what is called are colored as functions, `builtins` as a namespace, and the
functions the language has without it (`import`, `throw`, `toString`...) as functions too.
`jsonl` is JSON Lines, one value per line, colored and folded as JSON; it has no language
server, since JSON's would report every value after the first as an error.
A `.livemd` file is a Livebook notebook: Markdown, with its `elixir` code cells colored as
Elixir.
Markdown also uses a second, internal grammar for the text inside paragraphs; it does not
appear in the language list.

The "Comments" column is what Toggle Comment and Toggle Block Comment use (see
[Editing](editing.md)).

## How a file gets its language

1. **By file name**, then **by extension** (the text after the last dot). A name or an
   extension written exactly as a language lists it wins; failing that, letter case is
   ignored, so `Main.PY` is Python and `MAKEFILE` a Makefile. When two languages claim a file,
   the one registered last wins, so a grammar you install or an extension can take over a
   built-in one.
2. **A known name with something added**: `Dockerfile.dev` or `Makefile.am` take the language
   of `Dockerfile` or `Makefile`, from the part before the first dot. A name that starts with a
   dot is cut at the second one: `.env.local` and `.env.production` take the language of
   `.env`, `.bashrc.bak` that of `.bashrc`.
3. **JSON with comments**: a `.json` file inside a `.wye/`, `.vscode/` or
   `.config/wye/` folder, or named `tsconfig.*`, is `jsonc`.
4. **By its text**, for a file whose name names no language, and for an untitled tab: the
   first kilobyte and the last of the text are read, in this order:
   - a `#!` line: the program it runs (`#!/bin/sh`, `#!/usr/bin/python3.12`), or the one `env`
     runs, past its options (`#!/usr/bin/env -S node --flag`) and its `NAME=value`s. A version
     number at the end of the name is left out (`python3`, `ruby2.7`);
   - an Emacs mode line on the first line, or on the second after a `#!` line:
     `-*- mode: ruby -*-`, or `-*- ruby -*-`;
   - a Vim modeline in the first or last five lines: `vim: set ft=python:`, `vi:`, `ex:`, with
     `ft=`, `filetype=`, `syntax=` or `syn=`;
   - the start of the text: `<?php`, `<?xml`, `<!DOCTYPE html>`, `<html`, `<svg`, `%YAML`,
     `diff --git`, a mail of `git format-patch`, `\documentclass`.

   The name found is looked up among the programs Wye knows (`node` is JavaScript, `zsh` is
   shell, `Rscript` is R...), then as a language's name, then as an extension. The text is read
   again after each edit, so an untitled tab where you type `#!/bin/sh` becomes a shell
   script, and plain text again when the line goes.
5. Otherwise the file is plain text.

To choose a language by hand:

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `choose-language` | | View > Change Language…; the language name in the status bar | Pick a language for this file: "automatic" (by its name or its text), "plain text", or any language with a grammar |

The choice holds until the file is closed. It is not saved with the session, and it also
decides which language server the file is given to.

## Settings

Per-language settings go under `"languages"` in `settings.json`, keyed by the language's name.
They win over the general keys of the same name (see [Editing](editing.md)) and over the
language's built-in convention. They apply as soon as the file is saved.

```jsonc
{
    "languages": {
        // Keys, each optional:
        //   "tab_width":      columns of a tab stop, 1..16
        //   "indent_width":   spaces per indentation level, 1..16
        //   "use_tabs":       true or false
        //   "format_on_save": true or false (needs a language server)
        // Unset keys keep the language's convention, then the general setting.
        "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false },
        "python": { "format_on_save": true },
        "makefile": { "use_tabs": true },
        // A name that is not a known language applies to the files with that
        // extension: here *.thrift files.
        "thrift": { "indent_width": 2 },
    },
}
```

Numbers outside 1..16 are clamped. Keys other than these four are ignored. A language can also
be given its language server settings under `"lsp"`; see [Language servers](language-servers.md).

## Queries

Everything Wye asks of a language is a tree-sitter query, a `.scm` file. These are the files it
reads and the captures it uses:

| File | Captures and directives | What it gives |
| --- | --- | --- |
| `highlights.scm` | `@keyword`, `@string`, `@function`... (table below) | Colors |
| `injections.scm` | `@injection.content`, with `@injection.language` or `(#set! injection.language "name")`; `(#set! injection.combined)` | Another language inside this one, such as code blocks in Markdown or SQL in a string. Nested up to three levels |
| `folds.scm` | `@fold` | Blocks that Toggle Fold folds. Of the nodes starting on the cursor's line, the one that reaches furthest is folded |
| `indents.scm` | `@indent` | A new line typed inside such a node (after its first character, before its last) is indented one level deeper than the line where the node starts. The innermost node wins |
| `outline.scm` | `@item` (the whole symbol), `@name` (its name) | Go to Symbol, the outline panel, breadcrumbs and sticky lines. Nesting comes from items inside items |
| `runnables.scm` | `@item`, `@name`, optional `@parent`; `(#set! run.command "...")`, optional `(#set! run.results "...")`, `(#set! run.coverage "...")` and `(#set! debug.config "...")` | A ▶ in the gutter that runs the command in the terminal dock, and what its run reports |
| `cells.scm` | `@cell` | The lines that start a code cell, such as `# %%` in Python: a line across the view and a ▶ at each, and the cells in the outline by their titles. Only a capture at the start of its line counts, and its line must read `# %%` or `#%%`. See [Python](python.md#code-cells) |
| `locals.scm` | `@definition.KIND` | The names the file defines, as a `KIND` of your choosing, for `#defined?` in the highlights. Recomputed with every parse |

The predicates `#eq?`, `#match?` and `#any-of?` work, with their `#not-` forms. `#match?` uses
Wye's regular expressions (see [Editing](editing.md#find-and-replace-in-a-file)).
`(#defined? @capture "KIND")` holds when the capture's text is a name `locals.scm` captured as
`@definition.KIND` anywhere in the file; `#not-defined?` is its negation. Racket uses it to color
the macros a file defines where they are used.
In `outline.scm`, `(#offset! @name 0 START 0 END)` moves the name's ends by that many bytes,
as `(#offset! @name 0 1 0 -1)` drops the quotes around it. The rows must be 0 and the columns
between -99 and 99; otherwise it is ignored.

The language named by an injection is looked up by name, lower case, and failing that as a file
extension: a Markdown code block marked `py` or `h` finds Python or C.

**Highlight captures.** A capture's name is matched by its longest dotted prefix, so
`@function.builtin` is colored as `@function`. The theme color of each (see [Themes](themes.md)):

| Captures | Theme color |
| --- | --- |
| `keyword`, `include`, `conditional`, `repeat`, `exception`, `storageclass`, `type.qualifier` | `syn_keyword` |
| `string`, `character` | `syn_string` |
| `string.escape`, `escape` | `syn_escape` |
| `string.special.key` | `syn_property` |
| `string.special.symbol`, `constant`, `boolean`, `variable.builtin` | `syn_constant` |
| `comment` | `syn_comment` |
| `number`, `float`, `constant.numeric` | `syn_number` |
| `function`, `method` | `syn_function` |
| `type`, `constructor`, `module`, `namespace` | `syn_type` |
| `property`, `field` | `syn_property` |
| `operator`, `punctuation.special` | `syn_operator` |
| `punctuation`, `delimiter` | `syn_punctuation` |
| `label` | `syn_label` |
| `tag` | `syn_tag` |
| `attribute` | `syn_attribute` |
| `text.title` | `syn_title` (bold) |
| `text.emphasis` | `syn_emphasis` (italic) |
| `text.strong` | `syn_strong` (bold) |
| `text.uri`, `text.reference` | `syn_link` |
| `text.literal` | `syn_literal` |
| `diff.plus`, `inserted` | `git_added` |
| `diff.minus`, `deleted` | `git_deleted` |
| `variable`, `variable.parameter`, `parameter` | the text color |
| `embedded`, `none` | no color of their own |

Other names, such as `@spell` or helper captures starting with `_`, leave the color others gave.
When a language server sends semantic colors, they are painted over these, except over what
the grammar colored as a keyword (setting `semantic_highlighting`, see
[Language servers](language-servers.md)).

**Run marks.** In `run.command`, `{name}` is replaced by the text of `@name`, `{parent}` by the
text of `@parent` (what contains it, such as a test's class), `{file}` by the file's name,
`{path}` by its absolute path and `{dir}` by its folder, each quoted for the shell. `{junit}`
becomes the path of a temporary file for a report (JUnit XML, or Jest's JSON). `{name_re}` is
`{name}` with the characters regular expressions treat specially escaped by a backslash, for a
runner that takes a pattern. `{jstest}` is the Jest or Vitest command for the file, from the
folder of the nearest `package.json` that names one (see
[Terminal and tasks](terminal-and-tasks.md#run-buttons-in-the-gutter)), with its report in
`{junit}`; the ▶ does nothing, and the status bar says why, when there is none. At most one ▶ per line. A click runs
the command in a terminal of the dock, from the file's folder (see
[Terminal and tasks](terminal-and-tasks.md)).

`run.results` says what a run reports, so the gutter and Run > Test Results can show it:
`"junit"` (the file given as `{junit}`), `"libtest"` (the text of Rust's `cargo test`),
`"gotest"` (the text of `go test -v`) or `"jest"` (the JSON report of Jest or Vitest, in the file
given as `{junit}`; a result's name is the test's title and its class the innermost
`describe`, both matched whole, as titles are free text). A result belongs to a ▶ when the last part of its name
(after `::` or `.`, without `[parameters]` or `/subtests`) is the ▶'s name, and its class is the
▶'s `@parent` when there is one; a ▶ whose name is a result's class stands for all its tests.

`run.coverage` is a second command, for Run with Coverage: the same run with the language's
coverage tool, which writes its report to the file given as `{coverage}`, in any format
[Code coverage](coverage.md) reads (the format is told from the report's content). It takes the
placeholders of `run.command`. A ▶ without it has no Run with Coverage.

`debug.config` is a debug configuration in JSON, as in `.wye/debug.json` (see
[Debugger](debugger.md)), with the same placeholders, written inside JSON strings. Run > Debug
at Cursor starts it.

```scheme
((function_definition name: (identifier) @name) @item
 (#match? @name "^test")
 (#set! run.command "{python} -m pytest {file}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{name} --junitxml={junit}")
 (#set! debug.config "{\"label\": \"{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{name}\"]}"))
```

`{python}` is the project's Python interpreter (see [Python](python.md)), quoted for the
shell in a command and written inside the JSON string in a debug configuration.

The built-in ones are tests and entry points of Python, Rust and Go, tests of Jest and Vitest
in JavaScript, TypeScript and TSX, Makefile targets
(`make TARGET`) and LaTeX documents (a ▶ beside `\documentclass` runs `latexmk -pdf`); see
[Terminal and tasks](terminal-and-tasks.md#run-buttons-in-the-gutter).

## Adding a grammar of your own

Without rebuilding Wye, put a folder per language in `grammars/` in the configuration folder
(`$WYE_CONFIG_DIR/grammars`, else `$XDG_CONFIG_HOME/wye/grammars`, else
`~/.config/wye/grammars`). They are loaded when Wye starts or switches project.

```
grammars/
  thrift/
    language.json
    thrift.dylib           the compiled grammar (thrift.so on Linux)
    queries/
      highlights.scm       each query file is optional
      injections.scm
      folds.scm
      indents.scm
      outline.scm
      runnables.scm
      cells.scm
      locals.scm
```

`language.json`, JSON with comments allowed:

```jsonc
{
    "name": "thrift",                 // required, under 32 bytes; the name used everywhere
    "extensions": ["thrift"],         // without the dot
    "filenames": [],                  // whole file names
    "library": "thrift.dylib",        // default: <name>.dylib on macOS, <name>.so on Linux
    "tab_width": 0,                   // 0 or absent: not set
    "indent_width": 2,                // 0 or absent: not set
    "use_tabs": false,                // absent: not set
    "line_comment": "//",             // 1 to 7 bytes, no line break
    "block_comment": ["/*", "*/"],    // both 1 to 7 bytes
}
```

- The library must export `tree_sitter_<name>()` (for example `tree_sitter_thrift`) and be built
  for tree-sitter ABI 13 to 15. The usual way is `tree-sitter generate`, then compiling
  `src/parser.c` (and `src/scanner.c` if there is one) into a shared library.
- A grammar loaded this way is native code and runs inside Wye. Install only grammars you
  trust; Wye does not ask.
- A grammar of the same name or for the same extensions as a built-in language takes over
  those files.
- Problems (a missing `name`, a library that does not load, the wrong ABI, a query that does
  not compile) are printed on standard error, with the byte where a query fails.

A language that should be shared, or that brings a theme or commands with it, is better made
as an extension: see [Extensions](extensions.md).

## File icons

The file tree, the file finder, and the tabs (with `tab_icons`) show an icon for each file:
first by whole file name (`Dockerfile`, `Makefile`, `package.json`, `.gitignore`, `Cargo.lock`,
`LICENSE`, `README`...), then by extension, both ignoring case. Folders with a known role
(`src`, `tests`, `docs`, `build`, `node_modules`, `.github`, `third_party`, `config`...) have
a color of their own. Languages and tools have glyphs of Wye's own, not their logos. An icon
theme adds rules and replaces drawings (see [Icon themes](icon-themes.md)); a color theme
changes the colors (see [Themes](themes.md)).

```jsonc
{
    "file_icons": true,        // icons in the file tree and the file finder; default: true
    "file_icon_colors": true,  // each kind in its own color; false: like the text; default: true
    "tab_icons": false,        // icons in the tabs as well; default: false
    "icon_theme": "wye",       // "wye" or the name of an icon theme; default: "wye"
}
```

## Limits

- The text names a language only for a file whose name names none: a `#!/bin/sh` line in a
  `.txt` file leaves it plain text. A file too large to have a syntax tree keeps none, and a
  tab of excerpts is not read for it.
- Content is recognised from the marks listed above only: a file with no `#!` line, mode line
  or known start is not guessed from its words.
- BibTeX (`.bib`) is not highlighted.
- HTML templates (Jinja, ERB, Handlebars) are colored as plain HTML, their own tags left as text.
  `<script type="module">` is JavaScript like any other script; other script types are not
  told apart.
- For SQL, PL/pgSQL statements inside function bodies (`IF`, `LOOP`, `RAISE`) are not
  understood and lose their colors.
- In a very large file, a string or comment left open recolors the rest of the file in the
  background.
- The outline, breadcrumbs and sticky lines use the outline query only, not a language server.
- A `.h` file is always C: a C++ header named `.h` is colored as C until you choose C++ with
  View > Change Language….
- An Arduino sketch is given to clangd as C++ (`languageId` `cpp`), as it is: without the
  Arduino core's headers in its `compile_commands.json`, and without the `#include
  <Arduino.h>` and the prototypes the Arduino tools add before compiling, the board's
  functions and those used before their definition are reported as unknown. Arduino's own
  server (see [Language servers](language-servers.md)) does that work, and is set with
  `command`. The core's functions (`pinMode`, `digitalWrite`, `delay`) are colored as calls,
  like any other function; Wye does not tell them apart.
- In PHP, `#` comments are colored but Toggle Comment writes `//`. A file named `.inc` is C
  (a table or fragment written to be included), not PHP or assembly: choose another language
  with View > Change Language…. The HTML around the code is one document, so a tag opened in
  one HTML part and closed in another after some PHP is still understood, but HTML written
  inside a PHP string is a plain string.
- A `.h` file is C, even in an Objective-C project; `.m` is Objective-C, not MATLAB, and
  `.mm` (Objective-C++) is read as Objective-C, so its C++ loses colors.
- `.pl` is Perl, not Prolog, whose files are `.pro` and `.prolog` here: choose `prolog` with
  View > Change Language… for a Prolog file named `.pl`. A `.t` file is Perl (a test), also
  where another tool uses that extension. In Perl, POD is one comment: its commands (`=head1`)
  and its formatting codes are not colored, and SQL or HTML in a here-document is a string.
  Toggle Block Comment has no markers there, since Perl has none but POD. Folding a
  here-document hides its closing line too.
- The Prolog grammar does not know the priority of operators: `Head :- A, B` is read as
  `(Head :- A), B`. Colors do not depend on
  it, but the outline finds a clause's head only in the simplest shapes, and a string
  followed by a list in the arguments of a call (`f("a", [b])`) is a syntax error to it.
- In an F# signature file, a comment after a type is part of the type for the grammar, so the
  type's fold reaches it. The F# grammar can read some text in two ways (`s"${x}"` as a call of `s` taken as a name, or as a dotted
  name of one part), and after an edit Wye may keep the other reading than a fresh parse would.
  Both are valid trees, so the syntax fuzz target does not require them to be equal for F#.
- `cfg` files are taken for INI, which most are.
- The Caddyfile grammar does not read every Caddyfile: a matcher's condition with `=`
  (`query id=1`) is a syntax error to it. After such an error its scanner takes the rest of
  the file for the text of a heredoc, so everything below loses its colors and its folds.
  Embedded languages are not colored (a CEL expression, the text of a heredoc), and no
  language server is built in.
- A `po` file has no folds, no outline and no language server: a message's placeholders
  (`%{count}`, `%s`) are part of the string's color.
- A `.pio` file is PIO assembly: PlatformIO, whose name it recalls, has no such files. PIO
  assembly has no indentation rules of its own in Wye, and no language server is built in.
- Only the text form of STL is colored. Most `.stl` files are binary, which is not text:
  Wye does not show the model, in this form or the other. An STL file has nothing to fold,
  and a solid's name with Bash's special characters (`(`, `;`, `&`, a quote) loses its color.
- A Terraform file named `.hcl` (a test, `.tftest.hcl`, or Terragrunt's `terragrunt.hcl`) is
  plain HCL, without Terraform's colors or server: choose `terraform` with View > Change
  Language…. A `.sc` file is Scala (a script); SuperCollider's, which use the same extension,
  are not told apart.
- GraphQL written in another language's strings (`gql` template literals in JavaScript) is
  not colored as GraphQL. In Scala, a name is colored as a type when it starts with a capital
  letter, wherever it is.
- `gitcommit` does not tell a message's subject that is too long.
- `step` is read with a grammar made for IFC files. An instance of several types at once
  (`#7=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));`), which STEP models use for
  units, is a syntax error to it: its parts keep their colors and the lines after it are read
  as usual. Names of entities in lower case are errors too. The model is not drawn, an
  instance's number does not lead to the instance it names, and there is no language server.
- In Common Lisp and Emacs Lisp, a macro is known only by name: one of your own is colored
  as a call, and its body is indented as a list. Indentation is one level inside the innermost
  list, not the alignment of arguments Emacs's Lisp modes give; `defstruct` with options
  (`(defstruct (name ...) ...)`) is not in the outline.
- `lisp` reads every dialect as Scheme: Fennel's and Hy's tables in braces (`{:a 1}`) are
  not understood and lose their colors, though what follows them is colored again; Hy's
  `~` unquote is read as part of a symbol. A datum commented out with `#;` is a comment to
  four levels of nesting; deeper, it keeps its colors. `.scm` files are tree-sitter queries,
  not Scheme: choose `lisp` with View > Change Language… for a Scheme file named `.scm`.
- Emacs Lisp does not color function calls, only the forms its grammar knows.
- A `.cl` file is Common Lisp; OpenCL kernels, which use the same extension, are not told apart.
- Assembly is one loose grammar for every assembler, not each one's own: NASM and MASM macros
  (`%define`, `%macro`, `MACRO`), data declared after a name without a colon (`msg db "hi"`)
  and the C preprocessor's lines in a `.S` file are not understood, and lose their colors. A
  symbol named like a register (`a0`, `sp`) is colored as one. Toggle Comment writes `#` in
  `.asm` files too, where NASM and MASM want `;`. A label opens no fold and no indentation.
- In Nix, folding an indented string (`'' ... ''`) hides its closing line too; `inherit`ed
  attributes are not in the outline.
- A grammar library is loaded once and stays loaded until Wye quits.
