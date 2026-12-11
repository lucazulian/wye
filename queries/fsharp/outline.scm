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

(function_or_value_defn
  (function_declaration_left
    .
    (identifier) @name)) @item

(function_or_value_defn
  (value_declaration_left
    (identifier_pattern
      (long_identifier_or_op) @name))) @item

(member_defn
  (method_or_prop_defn
    name: (property_or_ident) @name)) @item
