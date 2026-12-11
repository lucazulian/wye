; A method is listed by the first part of its selector.
(class_interface
  .
  (identifier) @name) @item

(class_implementation
  .
  (identifier) @name) @item

(protocol_declaration
  .
  (identifier) @name) @item

(method_definition
  (method_type)
  .
  (identifier) @name) @item

(method_declaration
  (method_type)
  .
  (identifier) @name) @item

(function_definition
  declarator: (function_declarator
    declarator: (identifier) @name)) @item

(struct_specifier
  name: (type_identifier) @name
  body: (_)) @item
