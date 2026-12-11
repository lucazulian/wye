; Top-level definitions: (define (name ...) ...), (define name ...), (defun name ...),
; (defn name ...), (fn name ...), (defmodule name ...), (local name ...)...
(program
  (list
    .
    (symbol) @_def
    .
    (list
      .
      (symbol) @name)
    (#match? @_def "^define[a-z*-]*$")) @item)

(program
  (list
    .
    (symbol) @_def
    .
    (symbol) @name
    (#match? @_def "^(define[a-z*-]*|def[a-z-]*|fn|macro|local|var|global)$")) @item)
