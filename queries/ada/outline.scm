(package_declaration
  name: (_) @name) @item

(package_body
  name: (_) @name) @item

(generic_package_declaration
  (package_declaration
    name: (_) @name)) @item

(subprogram_body
  [
    (procedure_specification
      name: (_) @name)
    (function_specification
      name: (_) @name)
  ]) @item

(subprogram_declaration
  [
    (procedure_specification
      name: (_) @name)
    (function_specification
      name: (_) @name)
  ]) @item

(full_type_declaration
  .
  (identifier) @name) @item
