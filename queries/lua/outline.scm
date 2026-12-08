(function_declaration
  name: (_) @name) @item

(assignment_statement
  (variable_list . name: (_) @name)
  (expression_list . value: (function_definition))) @item
