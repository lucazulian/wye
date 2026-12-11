(namespace_definition
  name: (_) @name) @item

(class_declaration
  name: (name) @name) @item

(interface_declaration
  name: (name) @name) @item

(trait_declaration
  name: (name) @name) @item

(enum_declaration
  name: (name) @name) @item

(enum_case
  name: (name) @name) @item

(function_definition
  name: (name) @name) @item

(method_declaration
  name: (name) @name) @item

(const_declaration
  (const_element
    (name) @name)) @item

(property_declaration
  (property_element
    name: (variable_name) @name)) @item
