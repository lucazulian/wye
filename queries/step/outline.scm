; The two sections, by their keyword without its ";".
((header_section
  "HEADER;" @name) @item
  (#offset! @name 0 0 0 -1))

((data_section
  "DATA;" @name) @item
  (#offset! @name 0 0 0 -1))

; What the header says: FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA.
(header_entry
  (entity_name) @name) @item

; A STEP model's products, by their name: the first value, without its quotes.
((entity_instance
  (entity_name) @_kind
  (parameter_list
    (parameter_sequence
      .
      (parameter
        (string) @name)))
  (#eq? @_kind "PRODUCT")) @item
  (#offset! @name 0 1 0 -1))

; An IFC building's places, by their name: the third value, after the id and the owner.
((entity_instance
  (entity_name) @_kind
  (parameter_list
    (parameter_sequence
      .
      (parameter)
      .
      (parameter)
      .
      (parameter
        (string) @name)))
  (#any-of? @_kind "IFCPROJECT" "IFCSITE" "IFCBUILDING" "IFCBUILDINGSTOREY")) @item
  (#offset! @name 0 1 0 -1))
