(module_attribute
  name: (atom) @name) @item

(record_decl
  name: (atom) @name) @item

(type_alias
  name: (type_name name: (atom) @name)) @item

(opaque
  name: (type_name name: (atom) @name)) @item

(pp_define
  lhs: (macro_lhs name: (var) @name)) @item

; One entry per clause: the grammar keeps the clauses of a function apart.
(fun_decl
  clause: (function_clause name: (atom) @name)) @item
