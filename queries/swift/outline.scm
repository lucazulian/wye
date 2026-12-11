(class_declaration
  name: [
    (type_identifier)
    (user_type)
  ] @name) @item

(protocol_declaration
  name: (type_identifier) @name) @item

(function_declaration
  name: (simple_identifier) @name) @item

(protocol_function_declaration
  name: (simple_identifier) @name) @item

(init_declaration
  name: _ @name) @item

(property_declaration
  name: (pattern
    bound_identifier: (_) @name)) @item

(typealias_declaration
  name: (type_identifier) @name) @item

(enum_entry
  name: (simple_identifier) @name) @item
