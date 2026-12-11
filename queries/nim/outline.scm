; A routine or a type by its name, without the "*" that exports it.
(proc_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(func_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(method_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(iterator_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(template_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(macro_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(converter_declaration
  name: [
    (identifier) @name
    (exported_symbol
      (identifier) @name)
  ]) @item

(type_declaration
  (type_symbol_declaration
    name: [
      (identifier) @name
      (exported_symbol
        (identifier) @name)
    ])) @item
