(function_declaration name: (identifier) @name) @item
(test_declaration [(string) (identifier)] @name) @item
(variable_declaration
  (identifier) @name
  "="
  [
    (struct_declaration)
    (enum_declaration)
    (union_declaration)
    (opaque_declaration)
    (error_set_declaration)
  ]) @item
