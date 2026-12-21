; Tests of Jest and Vitest: test(), it() and describe() with a string as their name, also as
; test.only, it.skip, describe.each... They run with the runner the nearest package.json names
; ({jstest}: the runner, from that file's folder, on this file), filtered by the end of the
; full name, and report in Jest's JSON. The same query serves JavaScript, TypeScript and TSX.
((call_expression
   function: [
     (identifier) @_fn
     (member_expression
       object: (identifier) @_fn)
   ]
   arguments: (arguments
     .
     (string
       (string_fragment) @name))) @item
 (#any-of? @_fn "test" "it")
 (#set! run.command "{jstest} -t '(^| )'{name_re}'$'")
 (#set! run.results "jest"))

((call_expression
   function: [
     (identifier) @_fn
     (member_expression
       object: (identifier) @_fn)
   ]
   arguments: (arguments
     .
     (string
       (string_fragment) @name))) @item
 (#eq? @_fn "describe")
 (#set! run.command "{jstest} -t '(^| )'{name_re}'( |$)'")
 (#set! run.results "jest"))
