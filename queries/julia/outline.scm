(module_definition
  name: (_) @name) @item

(struct_definition
  (type_head
    [
      (identifier)
      (binary_expression
        .
        (_) @name)
      (parametrized_type_expression
        .
        (_) @name)
    ] @name)) @item

(abstract_definition
  (type_head) @name) @item

(function_definition
  (signature
    (call_expression
      .
      (_) @name))) @item

(macro_definition
  (signature
    (call_expression
      .
      (_) @name))) @item
