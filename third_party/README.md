# Third-party sources

Vendored so the build needs no network and no system packages for the
headless modules. Each folder keeps its upstream licence and a `COMMIT` file
naming the repository and the exact commit.

| Folder | What | Licence |
| --- | --- | --- |
| `tree-sitter/` | The tree-sitter runtime (`lib/src`, `lib/include` of the upstream repository) | MIT |
| `tree-sitter-c/` | Generated C parser and highlight query | MIT |
| `tree-sitter-json/` | Generated JSON parser and highlight query | MIT |
| `tree-sitter-python/` | Generated Python parser, scanner and highlight query | MIT |
| `tree-sitter-markdown/` | Generated Markdown block and inline parsers, scanners and queries | MIT |
| `tree-sitter-cpp/` | Generated C++ parser, scanner and queries (25 MB) | MIT |
| `tree-sitter-rust/` | Generated Rust parser, scanner and queries | MIT |
| `tree-sitter-javascript/` | Generated JavaScript parser, scanner and queries | MIT |
| `tree-sitter-typescript/` | Generated TypeScript and TSX parsers, scanners and highlight query | MIT |
| `tree-sitter-bash/` | Generated Bash parser, scanner and highlight query | MIT |
| `tree-sitter-yaml/` | Generated YAML parser, scanner and highlight query | MIT |
| `tree-sitter-toml/` | Generated TOML parser, scanner and highlight query | MIT |
| `tree-sitter-elixir/` | Generated Elixir parser, scanner and queries (12 MB) | Apache 2.0 |
| `tree-sitter-erlang/` | Generated Erlang parser, scanner and highlight query | Apache 2.0 |
| `tree-sitter-lua/` | Generated Lua parser, scanner and highlight query | MIT |
| `tree-sitter-haskell/` | Generated Haskell parser, scanner and highlight query (20 MB) | MIT |
| `tree-sitter-ocaml/` | Generated parsers for OCaml and its interfaces, scanners, highlight query (45 MB) | MIT |
| `tree-sitter-lean/` | Generated Lean 4 parser, scanner and highlight query (49 MB) | MIT |
| `tree-sitter-clojure/` | Generated Clojure parser | CC0 1.0 |
| `tree-sitter-gleam/` | Generated Gleam parser, scanner and highlight query | Apache 2.0 |
| `tree-sitter-r/` | Generated R parser, scanner and highlight query | MIT |
| `tree-sitter-roc/` | Generated Roc parser, scanner and highlight query | MIT |
| `tree-sitter-ruby/` | Generated Ruby parser, scanner and highlight query (15 MB) | MIT |
| `tree-sitter-zig/` | Generated Zig parser and highlight query | MIT |
| `tree-sitter-go/`, `tree-sitter-go-mod/` | Generated parsers for Go and go.mod, highlight queries | MIT |
| `tree-sitter-dockerfile/` | Generated Dockerfile parser, scanner and highlight query | MIT |
| `tree-sitter-caddyfile/` | Generated Caddyfile parser, scanner and highlight query, from the Caddy project's own grammar; Wye has its own folds, indents and outline | MIT |
| `tree-sitter-make/` | Generated Makefile parser and highlight query | MIT |
| `tree-sitter-cmake/` | Generated CMake parser, scanner and highlight query (`#lua-match?` turned into `#match?`) | MIT |
| `tree-sitter-css/` | Generated CSS parser, scanner and highlight query | MIT |
| `tree-sitter-scss/` | Generated SCSS parser, scanner and highlight query (added to CSS's) | MIT |
| `tree-sitter-less/` | Generated Less parser, scanner and highlight query (added to CSS's), from jimliang/tree-sitter-less | MIT |
| `tree-sitter-html/` | Generated HTML parser, scanner and its tag table, highlight and injection queries | MIT |
| `tree-sitter-latex/` | Generated LaTeX parser and scanner (v0.6.0, 44 MB), from the package its authors publish: the repository does not hold the generated parser; Wye has its own queries | MIT |
| `tree-sitter-awk/` | Generated AWK parser and scanner (v0.7.2); Wye has its own queries | MIT |
| `tree-sitter-racket/` | Generated Racket parser and scanner (after v0.25.0); Wye has its own queries | MIT |
| `tree-sitter-commonlisp/` | Generated Common Lisp parser (after v0.4.1, 5.6 MB), built on tree-sitter-clojure's reader; Wye has its own queries | MIT |
| `tree-sitter-elisp/` | Generated Emacs Lisp parser (after 1.7.2, ABI 15) and highlight query | MIT |
| `tree-sitter-scheme/` | Generated Scheme parser (after v0.25.0, ABI 15), used for the Lisp dialects without a grammar of their own; Wye has its own queries | MIT |
| `tree-sitter-php/` | Generated PHP parser and scanner (v0.25.2, 7 MB), the grammar of PHP inside HTML, with its shared scanner header and highlight query (Wye's colors added to it) | MIT |
| `tree-sitter-objc/` | Generated Objective-C parser (27 MB), built on tree-sitter-c, and highlight query (Wye's copy drops a pattern it cannot run) | MIT |
| `tree-sitter-java/` | Generated Java parser and highlight query | MIT |
| `tree-sitter-kotlin/` | Generated Kotlin parser (34 MB), scanner and highlight query | MIT |
| `tree-sitter-c-sharp/` | Generated C# parser (v0.25.0, 27 MB), scanner and highlight query | MIT |
| `tree-sitter-fsharp/` | Generated F# parser (56 MB) and scanner, with its shared scanner header and highlight query, and the grammar of signature files (`fsharp_signature/`, 17 MB), which Wye colors with its own queries | MIT |
| `tree-sitter-swift/` | Generated Swift parser (0.7.4, 22 MB), scanner and highlight query, from the tag `0.7.4-with-generated-files`: the main branch does not hold the generated parser | MIT |
| `tree-sitter-julia/` | Generated Julia parser (v0.25.0, 23 MB), scanner and highlight query | MIT |
| `tree-sitter-nim/` | Generated Nim parser (39 MB), scanner and highlight query | MPL 2.0 |
| `tree-sitter-elm/` | Generated Elm parser, scanner and highlight query | MIT |
| `tree-sitter-ada/` | Generated Ada parser and highlight query | MIT |
| `tree-sitter-perl/` | Generated Perl parser (v2.1.4, 12 MB), scanner and the tables it includes as headers, from the commit of the `release` branch made from that tag: the master branch does not hold the generated parser. Wye has its own queries | MIT |
| `tree-sitter-prolog/` | Generated Prolog parser, from Rukiza/tree-sitter-prolog; Wye has its own queries | ISC |
| `tree-sitter-proto/` | Generated Protocol Buffers parser (0.6.1) and highlight query | MIT |
| `tree-sitter-ini/` | Generated INI parser and highlight query (Wye's colors added to it) | Apache 2.0 |
| `tree-sitter-po/` | Generated parser of gettext's PO files and highlight query | MIT |
| `tree-sitter-diff/` | Generated diff parser (v0.2.0) and highlight query | MIT |
| `tree-sitter-gitcommit/` | Generated parser of git commit messages, scanner, highlight and injection queries | MIT |
| `tree-sitter-csv/` | Generated CSV and TSV parsers; Wye has its own queries | MIT |
| `tree-sitter-scala/` | Generated Scala parser (after v0.26.15, 29 MB), scanner and highlight query | MIT |
| `tree-sitter-graphql/` | Generated GraphQL parser and highlight query, from bkegley/tree-sitter-graphql | MIT |
| `tree-sitter-hcl/` | Generated HCL parser and scanner, for HCL and Terraform; Wye has its own queries | Apache 2.0 |
| `tree-sitter-openscad/` | Generated OpenSCAD parser (after v0.7.1) and highlight query | MIT |
| `tree-sitter-pio/` | Generated parser of the Raspberry Pi Pico's PIO assembly, scanner, highlight and injection queries | MIT |
| `tree-sitter-ifc/` | Generated parser of ISO 10303-21 files (0.1.0), from NepomukWolf/tree-sitter-ifc, for STEP models and IFC buildings; Wye has its own queries | MIT |
| `tree-sitter-asm/` | Generated assembly parser (after v0.24.0, ABI 14), from RubixDev/tree-sitter-asm; Wye has its own queries | MIT |
| `tree-sitter-nix/` | Generated Nix parser and scanner (after v0.3.0, ABI 15); Wye has its own queries | MIT |
| `tree-sitter-xml/` | Generated XML and DTD parsers and scanners (after v0.7.0); Wye has its own queries | MIT |
| `tree-sitter-query/` | Generated parser of tree-sitter's query language, the `.scm` files (after v0.8.0); Wye has its own queries | Apache 2.0 |
| `tree-sitter-sql/` | Generated SQL parser (v0.3.13, 47 MB), scanner for dollar-quoted strings and highlight query, from the package its authors publish: the repository does not hold the generated parser | MIT |

The grammars are refreshed with `python3 tools/fetch_grammars.py`, which pins
the commits. Nothing here is edited by hand; Wye's own queries (folds,
indentation, outline, and a few highlight and injection queries) live in
`queries/`. In all this is about 330 MB of generated C.
