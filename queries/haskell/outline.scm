(data_type
  name: (_) @name) @item

(newtype
  name: (_) @name) @item

(type_synonym
  name: (_) @name) @item

(class
  name: (_) @name) @item

(instance
  name: (_) @name) @item

; A signature stands for its function: the clauses would repeat the name.
(decl/signature
  name: (variable) @name) @item
