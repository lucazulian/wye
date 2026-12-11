; Prolog: a clause's head is colored as a function, a directive as a keyword, variables and
; atoms in their own colors.
(comment) @comment

(variable) @variable

(atom) @string.special.symbol

(quoted_atom) @string

(string) @string

(number) @number

(cut) @keyword

[
  (operator)
  (infix_operator)
  (prefix_operator)
] @operator

(functional_notation
  name: (atom) @function)

(directive_term
  (compound_term
    (functional_notation
      name: (atom) @keyword)))

(end) @punctuation.delimiter

[
  (bracket)
  (square_brackets)
  (curly_bracket)
] @punctuation.bracket
