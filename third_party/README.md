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
| `tree-sitter-typescript/` | Generated TypeScript parser, scanner and highlight query | MIT |
| `tree-sitter-bash/` | Generated Bash parser, scanner and highlight query | MIT |
| `tree-sitter-yaml/` | Generated YAML parser, scanner and highlight query | MIT |
| `tree-sitter-toml/` | Generated TOML parser, scanner and highlight query | MIT |
| `tree-sitter-elixir/` | Generated Elixir parser, scanner and queries (12 MB) | Apache 2.0 |
| `tree-sitter-erlang/` | Generated Erlang parser, scanner and highlight query | Apache 2.0 |

The grammars are refreshed with `python3 tools/fetch_grammars.py`, which pins
the commits. Nothing here is edited by hand; Wye's own queries (folds,
indentation, outline, and a few highlight and injection queries) live in
`queries/`. In all this is about 81 MB of generated C.
