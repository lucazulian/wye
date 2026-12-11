(comment) @comment

(identifier) @variable

; The type of a block: resource, variable, job, service...
(block
  (identifier) @type)

(attribute
  (identifier) @property)

(object_elem
  key: (expression
    (variable_expr
      (identifier) @property)))

(get_attr
  (identifier) @property)

(function_call
  (identifier) @function)

(for_intro
  (identifier) @variable)

[
  (string_lit)
  (quoted_template)
  (heredoc_template)
] @string

[
  (heredoc_start)
  (heredoc_identifier)
] @punctuation.special

[
  (template_interpolation_start)
  (template_interpolation_end)
  (template_directive_start)
  (template_directive_end)
  (strip_marker)
] @punctuation.special

(numeric_lit) @number

(bool_lit) @boolean

(null_lit) @constant.builtin

[
  "for"
  "endfor"
  "in"
  "if"
  "else"
  "endif"
] @keyword

[
  "!"
  "*"
  "/"
  "%"
  "+"
  "-"
  ">"
  ">="
  "<"
  "<="
  "=="
  "!="
  "&&"
  "||"
  "?"
  ":"
  "=>"
  "="
] @operator

(ellipsis) @operator

[
  ".*"
  "[*]"
] @punctuation.special

[
  "("
  ")"
  "["
  "]"
  (block_start)
  (block_end)
  (object_start)
  (object_end)
  (tuple_start)
  (tuple_end)
] @punctuation.bracket

[
  "."
  ","
] @punctuation.delimiter
