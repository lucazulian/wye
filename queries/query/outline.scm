; One item per pattern at the top: a node by its type, a group by the first node in it, an
; alternation by the capture after it.
(program
  (named_node
    name: (_) @name) @item)

(program
  (grouping
    .
    (named_node
      name: (_) @name)) @item)

(program
  (list
    (capture) @name) @item)

(program
  (field_definition
    (named_node
      name: (_) @name)) @item)
