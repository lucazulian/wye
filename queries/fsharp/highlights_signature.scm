; F# signature files (.fsi). Upstream's highlights.scm is written for the grammar of source
; files and names nodes this one does not have (expressions, bindings with a body), so
; tree-sitter refuses it here. These are the patterns of upstream's that apply to a signature,
; in its order: when several capture a node, the last one wins.

[
  (line_comment)
  (xml_doc)
  (block_comment)
] @comment

(xml_doc) @comment.documentation

(const
  [
    (_) @constant
    (unit) @constant.builtin
  ])

(type_name type_name: (_) @type.definition)
(exception_definition exception_name: (_) @type.definition)

; _type is not a supertype in this grammar, so its kinds are listed.
[
  (simple_type)
  (generic_type)
  (function_type)
  (compound_type)
  (postfix_type)
  (list_type)
  (paren_type)
  (static_type)
  (constrained_type)
  (flexible_type)
  (anon_record_type)
  (struct_type)
  (byref_type)
  (nullable_type)
  (atomic_type)
] @type

(type_argument) @type

(measure_atom (simple_type) @type)

(trait_member_constraint (identifier) @function.member)

(member_signature
  .
  (identifier) @function.member)

; `val x: int` in a type, and the named arguments of every signature: `val f: name: string ->
; string`, `new: width: int -> T`, `member M: ?x: int -> unit`.
(member_defn
  (identifier) @property)

(argument_name_spec
  "?"? @character.special
  name: (_) @variable.parameter)

(arguments_spec
  "*" @operator)

(union_type_case (identifier) @constructor)
(enum_type_case (identifier) @constructor)

(union_type_field . (identifier) @variable.member (_))

(record_fields
  (record_field
    .
    (identifier) @property))

(import_decl . (_) @module)
(named_module
  name: (_) @module)
(namespace
  name: (_) @module)
(module_defn
  (identifier) @module)

; A value is a function when its signature takes arguments.
(value_definition
  (value_declaration_left . (_) @variable))

(value_definition
  (value_declaration_left
    (identifier_pattern
      (long_identifier_or_op
        (identifier) @function)))
  (curried_spec
    (arguments_spec)))

[
  (xint)
  (int)
  (int16)
  (uint16)
  (int32)
  (uint32)
  (int64)
  (uint64)
  (nativeint)
  (unativeint)
] @number

[
  (ieee32)
  (ieee64)
  (float)
  (decimal)
] @number.float

(bool) @boolean

[
  (string)
  (triple_quoted_string)
  (verbatim_string)
  (char)
] @string

(compiler_directive_decl) @keyword.directive

(attribute
  target: (identifier)? @keyword
  (simple_type) @attribute)

[
  "("
  ")"
  "{"
  "}"
  "["
  "]"
  "{|"
  "|}"
] @punctuation.bracket

[
  "[<"
  ">]"
] @punctuation.special

[
  ","
  ":"
  "."
] @punctuation.delimiter

[
  "|"
  "="
  "->"
  "*"
  (infix_op)
  (op_identifier)
] @operator

(generic_type
  [
    "<"
    ">"
  ] @punctuation.bracket)

"when" @keyword.conditional

"open" @keyword.import

[
  "abstract"
  "delegate"
  "static"
  "inline"
  "mutable"
  "override"
  "rec"
  "global"
  (access_modifier)
] @keyword.modifier

"member" @keyword.function

[
  "enum"
  "type"
  "exception"
  "inherit"
  "interface"
  "and"
  "class"
  "struct"
] @keyword.type

[
  "begin"
  "end"
  "default"
  "get"
  "set"
  "new"
  "of"
  "val"
  "module"
  "namespace"
  "with"
] @keyword

"null" @constant.builtin

(preproc_if
  [
    "#if" @keyword.directive
    "#endif" @keyword.directive
  ]
  condition: (_)? @keyword.directive)

(preproc_else
  "#else" @keyword.directive)

(preproc_inactive) @comment

; Leading segments of a dotted path are members of the root; in a module or type path they are
; part of the name.
((long_identifier
  (identifier)+ @variable.member
  .
  (identifier)))

(namespace name: (long_identifier (identifier) @module))
(named_module name: (long_identifier (identifier) @module))
(import_decl (long_identifier (identifier) @module))
(module_abbrev (long_identifier (identifier) @module))
(simple_type (long_identifier (identifier) @type))
(exception_definition "=" (long_identifier (identifier) @type))
(attribute (simple_type (long_identifier (identifier) @attribute)))

((simple_type
   (long_identifier
     (identifier) @type.builtin))
 (#any-of? @type.builtin "bool" "byte" "sbyte" "int16" "uint16" "int" "uint" "int64" "uint64"
  "nativeint" "unativeint" "decimal" "float" "double" "float32" "single" "char" "string" "unit"))

; `[<Literal>] val answer: int = 42`: the name is a constant.
((value_definition
   (attributes
     (attribute
       (simple_type
         (long_identifier
           (identifier) @attribute))))
   (value_declaration_left
     .
     (identifier_pattern (long_identifier_or_op (identifier) @constant))))
 (#eq? @attribute "Literal"))
