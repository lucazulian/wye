; Tree-sitter queries, Wye's own colors over tree-sitter-query (Apache 2.0, see
; third_party/tree-sitter-query/LICENSE). Upstream's query is written for another editor. Later patterns
; win.

(identifier) @variable

; Node types, supertypes included: (expression/binary_expression).
(named_node name: (identifier) @type)
(named_node supertype: (identifier) @type)
(missing_node name: (identifier) @type)

; field: and !field
(field_definition name: (identifier) @property)
(negated_field (identifier) @property)

(capture) @label

; #match?, #set! and their parameters.
(predicate name: (identifier) @function)
(predicate "#" @function)
(predicate_type) @function
(parameters (identifier) @constant)
((parameters (identifier) @number)
 (#match? @number "^[-+]?[0-9]+(\\.[0-9]+)?$"))

"_" @keyword
"MISSING" @keyword

(string) @string
(escape_sequence) @string.escape
(comment) @comment

(quantifier) @operator
(negated_field "!" @operator)
"." @operator
; .match? is a predicate, not an anchor.
(predicate "." @function)

[":" "/"] @punctuation
["(" ")" "[" "]"] @punctuation
