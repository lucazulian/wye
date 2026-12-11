; The macros the file defines, which its highlights color as keywords where they are used:
; (define-syntax name ...), (define-syntax (name stx) ...), (define-syntax-rule (name ...) ...)
; and the like, at any depth.
(list
  . (symbol) @_define
  . [(symbol) @definition.macro (list . (symbol) @definition.macro)]
  (#match? @_define "^(define-syntax|define-syntax-rule|define-syntaxes|define-simple-macro|define-syntax-parser|define-syntax-parse-rule|define-macro)$"))
