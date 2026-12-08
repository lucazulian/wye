; For .mli files, whose grammar has no let bindings.
(module_definition
  (module_binding (module_name) @name)) @item

(module_type_definition
  (module_type_name) @name) @item

(type_binding
  name: (_) @name) @item

(exception_definition
  (constructor_declaration (constructor_name) @name)) @item

(value_specification
  (value_name) @name) @item

(external
  (value_name) @name) @item
