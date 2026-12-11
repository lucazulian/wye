; Headings, by their text, and elements with an id.
(element
  (start_tag
    (tag_name) @_tag
    (#match? @_tag "^[hH][1-6]$"))
  (text) @name) @item
(element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @name))
    (#eq? @_attr "id"))) @item
