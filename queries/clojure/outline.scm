(source
  (list_lit
    . (sym_lit name: (sym_name) @_define)
    . (sym_lit name: (sym_name) @name)
    (#match? @_define "^(ns|def[a-z-]*)$")) @item)
