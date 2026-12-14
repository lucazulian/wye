(namespace
  name: (_) @name) @item

(named_module
  name: (_) @name) @item

(module_defn
  (identifier) @name) @item

(type_definition
  (_
    (type_name
      type_name: (_) @name))) @item

(exception_definition
  exception_name: (_) @name) @item

(value_definition
  (value_declaration_left
    (identifier_pattern
      (long_identifier_or_op) @name))) @item

(member_defn
  (member_signature
    .
    (identifier) @name)) @item
