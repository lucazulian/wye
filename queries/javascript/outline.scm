(function_declaration
  name: (identifier) @name) @item

(generator_function_declaration
  name: (identifier) @name) @item

(class_declaration
  name: (_) @name) @item

(method_definition
  name: (_) @name) @item

(lexical_declaration
  (variable_declarator
    name: (identifier) @name
    value: [
      (arrow_function)
      (function_expression)
    ])) @item
