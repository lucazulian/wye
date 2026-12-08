(function_definition
  declarator: (function_declarator
    declarator: (_) @name)) @item

(function_definition
  declarator: (pointer_declarator
    declarator: (function_declarator
      declarator: (_) @name))) @item

(function_definition
  declarator: (reference_declarator
    (function_declarator
      declarator: (_) @name))) @item

(class_specifier
  name: (_) @name
  body: (_)) @item

(struct_specifier
  name: (_) @name
  body: (_)) @item

(enum_specifier
  name: (_) @name
  body: (_)) @item

(namespace_definition
  name: (_) @name) @item

(type_definition
  declarator: (type_identifier) @name) @item
