; Elements with an identifier (id, xml:id or name), by its value without the quotes, nested
; as in the document.
; Listing every element would bury the few that matter in a large file.
(element
  (STag
    (Attribute
      (Name) @_attr
      (AttValue) @name)
    (#match? @_attr "^(id|xml:id|name)$")
    (#offset! @name 0 1 0 -1))) @item
(element
  (EmptyElemTag
    (Attribute
      (Name) @_attr
      (AttValue) @name)
    (#match? @_attr "^(id|xml:id|name)$")
    (#offset! @name 0 1 0 -1))) @item
