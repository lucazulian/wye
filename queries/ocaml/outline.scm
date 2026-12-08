(module_binding
  (module_name) @name) @item

(module_type_definition
  (module_type_name) @name) @item

(type_binding
  name: (_) @name) @item

(exception_definition
  (constructor_declaration (constructor_name) @name)) @item

(compilation_unit
  (value_definition (let_binding pattern: (value_name) @name) @item))

(structure
  (value_definition (let_binding pattern: (value_name) @name) @item))

(value_specification
  (value_name) @name) @item

(external
  (value_name) @name) @item

(class_binding
  (class_name) @name) @item

(method_definition
  (method_name) @name) @item
