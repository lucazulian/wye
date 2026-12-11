(function_declaration
  name: (identifier) @name) @item

(class_declaration
  name: (_) @name) @item

(method_definition
  name: (_) @name) @item

(interface_declaration
  name: (type_identifier) @name) @item

(type_alias_declaration
  name: (type_identifier) @name) @item

(enum_declaration
  name: (identifier) @name) @item

(lexical_declaration
  (variable_declarator
    name: (identifier) @name
    value: [
      (arrow_function)
      (function_expression)
    ])) @item
