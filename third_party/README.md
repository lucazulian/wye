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
| `tree-sitter-make/` | Generated Makefile parser and highlight query | MIT |
| `tree-sitter-cmake/` | Generated CMake parser, scanner and highlight query (`#lua-match?` turned into `#match?`) | MIT |
| `tree-sitter-css/` | Generated CSS parser, scanner and highlight query | MIT |
| `tree-sitter-scss/` | Generated SCSS parser, scanner and highlight query (added to CSS's) | MIT |
| `tree-sitter-less/` | Generated Less parser, scanner and highlight query (added to CSS's), from jimliang/tree-sitter-less | MIT |
| `tree-sitter-html/` | Generated HTML parser, scanner and its tag table, highlight and injection queries | MIT |
| `tree-sitter-latex/` | Generated LaTeX parser and scanner (v0.6.0, 44 MB), from the package its authors publish: the repository does not hold the generated parser; Wye has its own queries | MIT |
| `tree-sitter-awk/` | Generated AWK parser and scanner (v0.7.2); Wye has its own queries | MIT |
| `tree-sitter-racket/` | Generated Racket parser and scanner (v0.25.0); Wye has its own queries | MIT |
| `tree-sitter-nix/` | Generated Nix parser and scanner (after v0.3.0, ABI 15); Wye has its own queries | MIT |
| `tree-sitter-xml/` | Generated XML and DTD parsers and scanners (v0.7.0); Wye has its own queries | MIT |
| `tree-sitter-query/` | Generated parser of tree-sitter's query language, the `.scm` files (v0.8.0); Wye has its own queries | Apache 2.0 |
| `tree-sitter-sql/` | Generated SQL parser (v0.3.13, 47 MB), scanner for dollar-quoted strings and highlight query, from the package its authors publish: the repository does not hold the generated parser | MIT |

The grammars are refreshed with `python3 tools/fetch_grammars.py`, which pins
the commits. Nothing here is edited by hand; Wye's own queries (folds,
indentation, outline, and a few highlight and injection queries) live in
`queries/`. In all this is about 330 MB of generated C.
