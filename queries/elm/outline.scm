(module_declaration
  name: (_) @name) @item

(value_declaration
  functionDeclarationLeft: (function_declaration_left
    .
    (lower_case_identifier) @name)) @item

(type_declaration
  name: (_) @name) @item

(type_alias_declaration
  name: (_) @name) @item

(port_annotation
  name: (_) @name) @item
