; Nix, Wye's own colors over tree-sitter-nix (MIT, see third_party/tree-sitter-nix/LICENSE).
; Later patterns win.

(comment) @comment
[(integer_expression) (float_expression)] @number
[(string_expression) (indented_string_expression)] @string
[(path_expression) (hpath_expression) (spath_expression) (uri_expression)] @string.special
[(escape_sequence) (dollar_escape)] @string.escape

(interpolation
  "${" @punctuation.special
  "}" @punctuation.special)

[
  "assert"
  "else"
  "if"
  "in"
  "inherit"
  "let"
  "or"
  "rec"
  "then"
  "with"
] @keyword

["(" ")" "[" "]" "{" "}"] @punctuation.bracket
["=" ";" "," "." ":" "@" (ellipses)] @punctuation.delimiter
(binary_expression operator: _ @operator)
(unary_expression operator: _ @operator)
(has_attr_expression "?" @operator)
(formal "?" @operator)

(variable_expression (identifier) @variable)

; Parameters: x in x: ..., and a, b in { a, b ? 1 }: ...
(function_expression universal: (identifier) @variable.parameter)
(formal name: (identifier) @variable.parameter)

; Attribute names, where they are set, inherited and selected.
(binding attrpath: (attrpath attr: (identifier) @property))
(inherited_attrs attr: (identifier) @property)
(select_expression attrpath: (attrpath attr: (identifier) @property))
(has_attr_expression attrpath: (attrpath attr: (identifier) @property))

; What is called: f x, and the last name of lib.strings.f x.
(apply_expression
  function: (variable_expression (identifier) @function))
(apply_expression
  function: (select_expression attrpath: (attrpath attr: (identifier) @function .)))

; An attribute whose value is a function: name = x: ...;
(binding
  attrpath: (attrpath attr: (identifier) @function .)
  expression: (function_expression))

; The functions and values the language has without builtins.
((variable_expression (identifier) @function.builtin)
  (#match? @function.builtin "^(abort|baseNameOf|derivation|dirOf|fetchGit|fetchTarball|fetchTree|fetchurl|fromTOML|import|isNull|map|placeholder|removeAttrs|scopedImport|throw|toString)$"))
((variable_expression (identifier) @constant.builtin)
  (#match? @constant.builtin "^(true|false|null)$"))
((variable_expression (identifier) @namespace)
  (#eq? @namespace "builtins"))
