; Inside parentheses, BEGIN ... END, CASE ... END and a SELECT's list of columns. FROM, WHERE and
; the other clauses stay at the level of their statement, as SQL is mostly written. A function's
; $$ body keeps the indentation of the line above: whether its BEGIN is indented varies.
[
  (column_definitions)
  (cte)
  (subquery)
  (list)
  (index_fields)
  (function_arguments)
  (enum_elements)
  (parenthesized_expression)
  (block)
  (case)
  (select)
] @indent
