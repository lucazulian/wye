; Tests (#[test], #[tokio::test]...), test modules (#[cfg(test)] mod tests) and main. Tests run
; with cargo test, filtered by name, and report in the test harness's own text. With coverage,
; cargo-llvm-cov runs the same tests and writes an LCOV report to {coverage}.
((attribute_item
   (attribute
     [
       (identifier) @_attr
       (scoped_identifier
         name: (identifier) @_attr)
     ]))
 .
 (attribute_item)*
 .
 (function_item
   name: (identifier) @name) @item
 (#eq? @_attr "test")
 (#set! run.command "cargo test {name}")
 (#set! run.coverage "cargo llvm-cov --lcov --output-path {coverage} test {name}")
 (#set! run.results "libtest"))

((attribute_item
   (attribute
     (identifier) @_cfg
     arguments: (token_tree
       (identifier) @_test)))
 .
 (mod_item
   name: (identifier) @name) @item
 (#eq? @_cfg "cfg")
 (#eq? @_test "test")
 (#set! run.command "cargo test {name}::")
 (#set! run.coverage "cargo llvm-cov --lcov --output-path {coverage} test {name}::")
 (#set! run.results "libtest"))

((source_file
   (function_item
     name: (identifier) @name) @item)
 (#eq? @name "main")
 (#set! run.command "cargo run"))
