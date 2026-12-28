; Tests and benchmarks of a _test.go file, and a program's main. Tests run with go test -v in
; the file's package, and report in its text. With coverage, the same run writes a cover
; profile to {coverage}.
((function_declaration
   name: (identifier) @name) @item
 (#match? @name "^Test([A-Z0-9_]|$)")
 (#set! run.command "go test -v -run '^{name}$' .")
 (#set! run.coverage "go test -v -coverprofile={coverage} -covermode=count -run '^{name}$' .")
 (#set! run.results "gotest"))

((function_declaration
   name: (identifier) @name) @item
 (#match? @name "^Benchmark([A-Z0-9_]|$)")
 (#set! run.command "go test -run '^$' -bench '^{name}$' ."))

((source_file
   (function_declaration
     name: (identifier) @name) @item)
 (#eq? @name "main")
 (#set! run.command "go run ."))
