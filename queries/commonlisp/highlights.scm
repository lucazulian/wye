; tree-sitter-commonlisp knows the shapes of the reader, defun and loop: which other list is a
; special form or a definition is told by its first symbol. The last pattern that captures a
; node gives its color.
[
  (comment)
  (block_comment)
  (dis_expr)
] @comment

[
  (num_lit)
  (complex_num_lit)
] @number

[
  (str_lit)
  (char_lit)
  (path_lit)
] @string

(format_specifier) @string.escape

(kwd_lit) @string.special.symbol

(nil_lit) @constant.builtin

((sym_lit) @constant.builtin
  (#match? @constant.builtin "^[tT]$"))

[
  "("
  ")"
] @punctuation.bracket

; What a list calls.
(list_lit
  .
  (sym_lit) @function)

(list_lit
  .
  (package_lit
    symbol: (sym_lit) @function))

(var_quoting_lit
  value: (sym_lit) @function)

; Special operators and the standard macros that shape code.
((list_lit
  .
  (sym_lit) @keyword)
  (#match? @keyword "^(let[*]?|flet|labels|macrolet|symbol-macrolet|lambda|if|when|unless|cond|case|ecase|ccase|typecase|etypecase|ctypecase|and|or|progn|prog1|prog2|block|return|return-from|tagbody|go|loop|do[*]?|dolist|dotimes|setf|setq|psetf|psetq|incf|decf|push|pop|quote|function|unwind-protect|handler-case|handler-bind|restart-case|ignore-errors|multiple-value-bind|multiple-value-prog1|destructuring-bind|with-[a-z-]+|declare|declaim|proclaim|the|eval-when|in-package|locally|load-time-value|catch|throw|assert|check-type|def[a-z-]*|define-[a-z-]+)$"))

(defun_keyword) @keyword

(defun_header
  function_name: (sym_lit) @function)

; &optional, &rest, &key... in a lambda list.
(defun_header
  lambda_list: (list_lit
    (sym_lit) @keyword
    (#match? @keyword "^&")))

(loop_macro
  "loop" @keyword)

; The words of loop's clauses.
[
  (for_clause_word)
  (accumulation_verb)
  "for"
  "as"
  "with"
  "do"
  "while"
  "until"
  "repeat"
  "when"
  "if"
  "unless"
  "always"
  "thereis"
  "never"
  "else"
] @keyword

; The variable a defvar names, and the type a defclass names.
((list_lit
  .
  (sym_lit) @_def
  .
  (sym_lit) @variable)
  (#match? @_def "^(defvar|defparameter|defconstant)$"))

((list_lit
  .
  (sym_lit) @_def
  .
  (sym_lit) @type)
  (#match? @_def "^(defclass|defstruct|define-condition|deftype)$"))
