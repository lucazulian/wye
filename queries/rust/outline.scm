(function_item
  name: (identifier) @name) @item

(struct_item
  name: (type_identifier) @name) @item

(enum_item
  name: (type_identifier) @name) @item

(trait_item
  name: (type_identifier) @name) @item

(impl_item
  type: (_) @name) @item

(mod_item
  name: (identifier) @name) @item

(macro_definition
  name: (identifier) @name) @item

(const_item
  name: (identifier) @name) @item

(static_item
  name: (identifier) @name) @item

(type_item
  name: (type_identifier) @name) @item
