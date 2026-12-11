(class_definition
  name: (identifier) @name) @item

(object_definition
  name: (identifier) @name) @item

(trait_definition
  name: (identifier) @name) @item

(enum_definition
  name: (identifier) @name) @item

(function_definition
  name: (identifier) @name) @item

(function_declaration
  name: (identifier) @name) @item

(type_definition
  name: (type_identifier) @name) @item

; Values of a class or of the file, not the locals of a body.
(template_body
  (val_definition
    pattern: (identifier) @name) @item)

(compilation_unit
  (val_definition
    pattern: (identifier) @name) @item)
