; Added to tree-sitter-php's own query (third_party/tree-sitter-php/queries/highlights.scm),
; which does not color the names a declaration gives to a type.
(class_declaration
  name: (name) @type)

(interface_declaration
  name: (name) @type)

(trait_declaration
  name: (name) @type)

(enum_declaration
  name: (name) @type)

(enum_case
  name: (name) @constant)

; Upstream colors __construct as a constructor, then as any method: here the first wins.
((method_declaration
  name: (name) @constructor)
  (#eq? @constructor "__construct"))
