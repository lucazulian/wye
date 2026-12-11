; Racket, Wye's own colors over tree-sitter-racket (MIT, see third_party/tree-sitter-racket/LICENSE).
; The grammar only knows the shapes of the reader: which list is a definition is told by its
; first symbol. Later patterns win.

(symbol) @variable
(keyword) @string.special.symbol
(number) @number
(decimal) @number
(boolean) @boolean
(character) @character
[(string) (byte_string) (here_string)] @string
(regex) @string.regex
(escape_sequence) @string.escape
[(comment) (block_comment) (sexp_comment)] @comment

; #lang racket/base, #reader, #!
(extension) @keyword
(lang_name) @namespace

["(" ")" "[" "]" "{" "}"] @punctuation.bracket
(dot) @punctuation.delimiter
["'" "`" "#'" "#`" "," ",@" "#," "#,@" "#&"] @operator

; A quoted symbol is a value, not a variable.
(quote (symbol) @constant)

; The head of a form is what is called.
(list . (symbol) @function)

; What let, for and the like bind: in (let ([t a]) ...) or (let loop ([i 0]) ...), t and i
; are names, not calls.
(list
  . (symbol) @_form
  . (symbol)?
  . (list (list . (symbol) @variable))
  (#match? @_form "^(let|let\\*|letrec|letrec\\*|let-syntax|letrec-syntax|for|for\\*|for/[a-z-]+|for\\*/[a-z-]+|parameterize|with-syntax|syntax-parameterize|fluid-let)$"))

; A macro the file defines (see locals.scm) is syntax, where it heads a list; where it is
; defined, the patterns below color it as the name being defined.
(list
  . (symbol) @keyword
  (#defined? @keyword "macro"))

; The name being defined: (define (f x) ...), (define-syntax m ...), (struct point ...).
; (define x ...) leaves x a variable: what it holds is not known.
(list
  . (symbol) @keyword
  . (list . (symbol) @function)
  (#match? @keyword "^(define|define/contract|define/public|define/private|define/override|define-syntax|define-syntax-rule|define-for-syntax|define-macro)$"))

(list
  . (symbol) @keyword
  . (symbol) @function
  (#match? @keyword "^(define-syntax|define-for-syntax)$"))

(list
  . (symbol) @keyword
  . (symbol) @type
  (#match? @keyword "^(struct|define-struct|module|module\\*|module\\+|define-signature|define-unit|class|interface)$"))

(list
  . (symbol) @keyword
  (#match? @keyword "^(define[a-z/*+-]*|lambda|λ|case-lambda|let|let\\*|letrec|letrec\\*|let-values|let\\*-values|letrec-values|let-syntax|letrec-syntax|let/cc|let/ec|if|cond|case|when|unless|and|or|begin|begin0|begin-for-syntax|do|for|for/[a-z-]+|for\\*|for\\*/[a-z-]+|set!|quote|quasiquote|unquote|unquote-splicing|syntax|quasisyntax|unsyntax|syntax-case|syntax-rules|syntax-parse|with-syntax|match|match\\*|match-define|match-let|match-lambda|require|provide|all-defined-out|all-from-out|only-in|except-in|prefix-in|rename-in|rename-out|contract-out|for-syntax|for-label|module|module\\*|module\\+|struct|parameterize|with-handlers|class|class\\*|interface|field|init|init-field|inherit|public|private|override|delay|lazy|else)$"))

