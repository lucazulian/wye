; JSX, for the JavaScript and TSX grammars, which have its nodes (TypeScript's does not).
; Lower-case names are HTML elements; capitalised ones are components, colored as types.
(jsx_opening_element
  name: (identifier) @tag
  (#match? @tag "^[a-z]"))
(jsx_closing_element
  name: (identifier) @tag
  (#match? @tag "^[a-z]"))
(jsx_self_closing_element
  name: (identifier) @tag
  (#match? @tag "^[a-z]"))
(jsx_opening_element
  name: (identifier) @type
  (#match? @type "^[A-Z]"))
(jsx_closing_element
  name: (identifier) @type
  (#match? @type "^[A-Z]"))
(jsx_self_closing_element
  name: (identifier) @type
  (#match? @type "^[A-Z]"))
(jsx_attribute
  (property_identifier) @attribute)
(jsx_opening_element
  ["<" ">"] @punctuation.bracket)
(jsx_closing_element
  ["</" ">"] @punctuation.bracket)
(jsx_self_closing_element
  ["<" "/>"] @punctuation.bracket)
