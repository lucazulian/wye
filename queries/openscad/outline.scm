(module_item
  (identifier) @name) @item

(function_item
  (identifier) @name) @item

; The variables of the file, its parameters in the Customizer, not those of a body.
(source_file
  (var_declaration
    (assignment
      name: (identifier) @name)) @item)
