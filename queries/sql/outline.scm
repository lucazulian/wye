; The statements that define something, by the name of what they define. The name is the one
; right after the kind of object (or after IF NOT EXISTS): the other names in these statements,
; a REFERENCES, a sequence's OWNED BY, a trigger's table, belong to other objects.
(create_table [(keyword_table) (keyword_exists)] . (object_reference) @name) @item
(create_view [(keyword_view) (keyword_exists)] . (object_reference) @name) @item
(create_materialized_view [(keyword_view) (keyword_exists)] . (object_reference) @name) @item
(create_function (keyword_function) . (object_reference) @name) @item
(create_procedure (keyword_procedure) . (object_reference) @name) @item
(create_type (keyword_type) . (object_reference) @name) @item
(create_sequence [(keyword_sequence) (keyword_exists)] . (object_reference) @name) @item
(create_trigger [(keyword_trigger) (keyword_exists)] . (object_reference) @name) @item
(create_policy (keyword_policy) . (object_reference) @name) @item
(create_schema [(keyword_schema) (keyword_exists)] . (identifier) @name) @item
(create_database [(keyword_database) (keyword_exists)] . (identifier) @name) @item
(create_role
  . (keyword_create) . [(keyword_role) (keyword_user) (keyword_group)] . (identifier) @name) @item

; An index without a name is left out: its table's name would stand for it.
(create_index column: (_) @name) @item
