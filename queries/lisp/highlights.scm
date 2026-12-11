; The Lisp dialects without a grammar of their own, read by tree-sitter-scheme. What a list is
; (a definition, a special form, a call) is told by its first symbol, with the names that
; Scheme, Fennel, Hy, LFE and Arc share or nearly share. The last pattern that captures a node
; gives its color.
(number) @number

[
  (string)
  (character)
] @string

(escape_sequence) @string.escape

(boolean) @constant.builtin

(keyword) @string.special.symbol

((symbol) @string.special.symbol
  (#match? @string.special.symbol "^:."))

(directive) @keyword

[
  "("
  ")"
  "["
  "]"
] @punctuation.bracket

[
  "'"
  "`"
  ","
  ",@"
] @operator

; What a list calls.
(list
  .
  (symbol) @function)

; Special forms and the macros that shape code.
((list
  .
  (symbol) @keyword)
  (#match? @keyword "^(define[a-z*-]*|def[a-z-]*|lambda|fn|let[a-z*-]*|letrec[*]?|local|var|global|set[v!]?|setq|if|when|unless|cond|case|match|and|or|begin|do|progn|quote|quasiquote|unquote|syntax-rules|syntax-case|with-[a-z-]+|import|export|require|module|library|loop|recur|while|for|each|try|catch|finally|raise|guard|dynamic-wind|parameterize|receive)$"))

; The name being defined: a function...
((list
  .
  (symbol) @_def
  .
  (list
    .
    (symbol) @function))
  (#match? @_def "^define[a-z*-]*$"))

((list
  .
  (symbol) @_def
  .
  (symbol) @function)
  (#match? @_def "^(defun|defn-?|defmacro|defsyntax|define-syntax|fn|lambda|macro)$"))

; ...or a value.
((list
  .
  (symbol) @_def
  .
  (symbol) @variable)
  (#match? @_def "^(define|def|defvar|defparameter|defconstant|setv|local|var|global)$"))

[
  (comment)
  (block_comment)
  (sexp_comment)
] @comment

; Inner nodes are painted over outer ones: what a #; comments out is made a comment again, to
; four levels down.
(sexp_comment
  (_) @comment)

(sexp_comment
  (_
    (_) @comment))

(sexp_comment
  (_
    (_
      (_) @comment)))

(sexp_comment
  (_
    (_
      (_
        (_) @comment))))
