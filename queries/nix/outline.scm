; Every attribute bound, in a set or a let, at any depth, by its path: a.b.c = ...; is one item
; named a.b.c, and the attributes of the set it holds are listed under it.
(binding
  attrpath: (attrpath) @name) @item
