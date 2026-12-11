; Top-level definitions and modules, by the name they define; definitions inside a module
; are listed under it.
(list
  . (symbol) @_define
  . [(symbol) @name (list . (symbol) @name)]
  (#match? @_define "^(define[a-z/*+-]*|struct|module|module\\*|module\\+)$")) @item
